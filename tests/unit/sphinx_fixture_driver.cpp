#include <cstdio>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "core/sphinx/compiler.h"
#include "core/sphinx/fight.h"
#include <map>
#include "core/detmath.h"
#include "host/sphinx_packages.h"
#include "sphinx_test_support.h"
#include "sphinx_boundary_fixtures.h"

using namespace amr::sphinx;
using namespace amr::sphinx::test;

namespace {

struct Trace : QueryPort, MovementPort {
    const Image* image = nullptr;
    bool no_block = false, in_camera = false;
    float standoff = 0;
    std::vector<uint32_t> slots;
    std::vector<std::string> effects;

    std::optional<int32_t> condition(Handle, const Inputs&, const Condition& row) override {
        if (row.selector == Selector::NoBlockToPlayer) return no_block;
        if (row.selector == Selector::SelfInPlayerCamaraView) return in_camera;
        return std::nullopt;
    }

    void visit(Handle, Id package, uint32_t slot) override {
        slots.push_back(slot);
        if (!image) return;
        const auto& t = image->data();
        const auto& action = t.actions[t.slots[t.packages[package].slots.first + slot]];
        if (action.opcode == Opcode::WaitTime)
            effects.push_back("wait_seconds=" + std::to_string(t.waits[action.operand.first]));
    }

    bool start(ActionToken, const ApproachRequest& request) override {
        standoff = request.standoff_uu;
        effects.push_back("request_approach=" + std::to_string(standoff));
        return true;
    }

    MovementStatus poll(ActionToken, float, const Inputs&) override { return MovementStatus::Arrived; }
    void release(ActionToken, MovementStatus) override {}
};

std::string target_name(const Image& image, const Brain& brain) {
    if (brain.status() != Status::Transfer) return "";
    return std::string(image.text(image.data().packages[brain.transfer().package].name));
}

bool authored(const std::shared_ptr<const Image>& image, bool followup) {
    uint32_t export_no = 0;
    Inputs in;
    Vec3 player;
    BrainInit init;
    Trace trace;
    std::cin >> export_no;
    if (followup) {
        std::cin >> in.world_units_per_meter;
        trace.image = image.get();
    } else {
        std::cin >> in.pawn_position.x >> in.pawn_position.y >> in.pawn_position.z
                 >> player.x >> player.y >> player.z >> trace.no_block >> trace.in_camera >> init.variant;
        in.player_position = player;
    }

    if (!std::cin) return false;
    Ports ports{trace, nullptr, &trace};
    auto brain = Brain::create(image, image->find_pawn(host::first_fight, 80), owner, init);
    if (!brain || !brain->start(image->find_package(host::first_fight, export_no))) return false;
    const auto status = brain->step(0.f, in, ports);
    if (followup) {
        for (int i = 0; i < 80 && brain->status() == Status::Blocked; ++i)
            brain->step(0.25f, in, ports);
        if (brain->status() != Status::Transfer) return false;
        trace.effects.push_back("request_package=" + target_name(*image, *brain));
        for (const auto& effect : trace.effects) std::cout << '\t' << effect;
    } else {
        if (status != Status::Transfer && status != Status::Boundary) return false;
        std::cout << '\t' << distance_player(in).value() << '\t' << brain->variant()
                  << '\t' << target_name(*image, *brain);
        for (auto slot : trace.slots) std::cout << '\t' << slot;
    }
    return true;
}

bool player_hit() {
    PlayerHitMessage msg{owner};
    BrainInit init;
    std::cin >> msg.victim_is_player >> msg.owner_controller_resolved >>
        msg.compatible_brain_resolved >> init.hit_player;
    const auto image = tape({});
    auto brain = Brain::create(image, 0, owner, init);
    brain->deliver_player_hit(msg);
    std::cout << '\t' << brain->hit_player();
    return true;
}

bool wait() {
    float duration = 0;
    unsigned count = 0;
    if (!(std::cin >> duration >> count) || count > 64) return false;
    Image::Tables t;
    t.waits = {duration};
    const auto image = tape({op(Opcode::WaitTime)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    QueryPort query;
    Ports ports{query};
    if (!brain->start(0) || brain->step(0, {}, ports) != Status::Blocked) return false;
    for (unsigned i = 0; i < count; ++i) {
        float dt = 0;
        if (!(std::cin >> dt)) return false;
        const auto status = brain->step(dt, {}, ports);
        std::cout << '\t' << brain->wait_remaining() << '\t' << (status == Status::Blocked);
    }
    return true;
}

bool random_jump() {
    int32_t slot = 0;
    uint32_t count = 0, draw_value = 0;
    if (!(std::cin >> slot >> count >> draw_value) || slot < 0 || slot > 64 || count > 64)
        return false;
    Image::Tables t;
    int32_t max_slot = slot + 1;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t target = 0;
        if (!(std::cin >> target) || target < 0 || target > 64 || target == slot) return false;
        t.targets.push_back(target);
        if (target > max_slot) max_slot = target;
    }
    t.waits = {1};
    std::vector<Action> actions(max_slot + 1, op(Opcode::WaitTime));
    for (int32_t i = 0; i < slot; ++i) actions[i] = op(Opcode::ConditionJump);
    actions[slot] = op(Opcode::RandomJump);
    actions[slot].operand.count = count;
    const auto image = tape(std::move(actions), std::move(t));
    // Invert the first LCG step to reproduce the supplied draw.
    const uint32_t seed = (draw_value - 1013904223u) * 4276115653u;
    auto brain = Brain::create(image, 0, owner, {seed});
    QueryPort query;
    Ports ports{query};
    if (!brain->start(0) || brain->step(0, {}, ports) != Status::Blocked) return false;
    std::cout << '\t' << brain->location().cursor - 1 << '\t' << brain->rng_draws();
    return true;
}

bool exit_boundary() {
    size_t actions = 0, cursor = 0, count = 0;
    if (!(std::cin >> actions >> cursor >> count) || actions > 64 || count > 64 || cursor != 0)
        return false;
    std::vector<Action> tape_actions;
    for (size_t i = 0; i < actions; ++i) {
        std::string action;
        std::cin >> action;
        if (action == "Exit") tape_actions.push_back(op(Opcode::Exit));
        else if (action == "PlaySound") tape_actions.push_back(op(Opcode(1)));
        else return false;
    }
    const auto image = tape(std::move(tape_actions));
    auto brain = Brain::create(image, 0, owner);
    Trace trace;
    Ports ports{trace};
    if (!brain->start(0)) return false;
    for (size_t i = 0; i < count; ++i) {
        const auto status = brain->step(0, {}, ports);
        if (status != Status::Boundary && status != Status::Complete) return false;
        std::cout << '\t' << brain->location().cursor << '\t' << (status == Status::Boundary);
    }
    for (auto slot : trace.slots) std::cout << '\t' << slot;
    return true;
}

bool distance_scale() {
    Inputs in;
    unsigned count = 0;
    if (!(std::cin >> in.world_units_per_meter >> count) || count > 64) return false;
    Image::Tables t;
    std::vector<Action> actions;
    for (unsigned i = 0; i < count; ++i) {
        Approach approach;
        std::cin >> approach.distance_m;
        t.approaches.push_back(approach);
        actions.push_back(op(Opcode::PreAttackDist, i));
    }
    const auto image = tape(std::move(actions), std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Trace trace;
    Ports ports{trace, nullptr, &trace};
    if (!brain->start(0) || brain->step(0, in, ports) != Status::Blocked) return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto status = brain->step(0, in, ports);
        if (status != (i == count - 1 ? Status::Boundary : Status::Blocked)) return false;
        std::cout << '\t' << trace.standoff;
    }
    return true;
}

using Images = std::map<std::string, std::shared_ptr<const Image>>;

const Image* fixture_image(Images& images, const char* directory, const std::string& package) {
    auto existing = images.find(package);
    if (existing != images.end()) return existing->second.get();
    amr::Linker linker;
    std::string error;
    if (!host::load(linker, directory, {package}, error)) {
        std::cerr << error << '\n';
        return nullptr;
    }
    auto result = compile_level(linker, *linker.packages().back());
    if (!result.image) {
        std::cerr << result.error << '\n';
        return nullptr;
    }
    return images.emplace(package, std::move(result.image)).first->second.get();
}

Config exported_config(const Image& image, const std::string& package, uint32_t export_no) {
    for (const Record& record : image.data().records) {
        if (record.asset >= image.data().assets.size()) continue;
        const auto& asset = image.data().assets[record.asset];
        if (asset.export_number == export_no && image.text(asset.package) == package)
            return {image, record.fields};
    }
    return {image, {}};
}

bool runtime_fixture(Images& images, const char* directory, const std::string& command) {
    std::string package;
    uint32_t export_no = 0;
    if (!(std::cin >> package >> export_no)) return false;
    const auto* image = fixture_image(images, directory, package);
    if (!image) return false;
    if (command == "health") {
        int32_t health = 0;
        if (!(std::cin >> health)) return false;
        const Id pawn = image->find_pawn(package, export_no);
        if (pawn == invalid_id) return false;
        const auto& t = image->data();
        const auto& def = t.pawns[pawn];
        const Id selected = health_package(*image, pawn, health);
        std::cout << '\t' << (selected == invalid_id ? 0 : t.assets[t.records[t.packages[selected].record].asset].export_number);
        if (def.health_packages.count) {
            const Id first = t.package_lists[def.health_packages.first];
            std::cout << '\t' << health_threshold({*image, t.records[t.packages[first].record].fields},
                Config{*image, t.records[def.record].fields}.integer("HealthMax"));
        }
        return true;
    }
    const Config config = exported_config(*image, package, export_no);
    if (!config.fields.count) return false;
    unsigned variant = 0, draw = 0;
    if (!(std::cin >> variant >> draw)) return false;
    if (command == "attack") {
        unsigned group = 0;
        bool eligible = false, blocked = false, in_range = false;
        if (!(std::cin >> group >> eligible >> blocked >> in_range) || group > 1) return false;
        const Id pawn = image->find_pawn(package, 80);
        if (pawn == invalid_id) return false;
        const auto fight = read_fight_config(config, image->data().pawns[pawn].packages);
        if (variant >= fight.variants.size()) return false;
        const int32_t slot = eligible ? admit_attack(weighted_slot(fight.variants[variant].weights[group], draw),
                                                      blocked, group || in_range) : -1;
        std::cout << '\t' << slot << '\t' << eligible << '\t';
        if (slot >= 0 && size_t(slot) < fight.attacks[group].size()) {
            const Id id = fight.attacks[group][slot];
            if (id == invalid_id) return false;
            std::cout << image->text(image->data().packages[id].name);
        }
        return true;
    }
    auto fight = read_fight_config(config, {});
    if (variant >= fight.subconditions.size()) return false;
    auto& rows = fight.subconditions[variant];
    int32_t lower = 0, upper = 0, remaining = 0;
    if (!(std::cin >> lower >> upper >> remaining) || rows.size() != 1) return false;
    rows[0].remaining = remaining;
    const auto result = check_subconditions(rows, {{9, {}, lower, upper}}, true, draw);
    std::cout << '\t' << (result ? result->slot : -1) << '\t' << rows[0].remaining;
    return true;
}

bool continuation() {
    std::string kind;
    uint32_t cursor = 0, slots = 0;
    if (!(std::cin >> kind >> cursor >> slots) || cursor >= slots || slots > 32) return false;
    Image::Tables t;
    t.waits = {0.f};
    for (uint32_t i = 0; i < slots; ++i) {
        t.slots.push_back(i);
        t.actions.push_back(op(Opcode::WaitTime));
    }
    if (kind != "subcondition-interrupt")
        t.actions[cursor] = op(Opcode::RunAnotherPackage, 0, 1, UseCookedIndex |
                              (kind == "nested-call" ? SaveContext : 0));
    t.slots.push_back(slots);
    t.actions.push_back(op(Opcode::Exit));
    t.packages = {{invalid_id, 0, {0, slots}}, {invalid_id, 0, {slots, 1}}};
    t.package_lists = {0, 1};
    t.pawns.push_back({invalid_id, 0, {0, 2}, {}});
    auto image = std::make_shared<const Image>(std::move(t));
    auto brain = Brain::create(image, 0, owner);
    brain->start(0);
    Trace trace;
    Ports ports{trace};
    if (kind == "subcondition-interrupt") {
        for (uint32_t i = 0; i < cursor; ++i) brain->step(0.f, {}, ports);
        if (!brain->interrupt(1, true)) return false;
    } else {
        for (uint32_t i = 0; i <= cursor; ++i) brain->step(0.f, {}, ports);
        if (!brain->enter_transfer()) return false;
    }
    const auto saved = brain->saved_cursor();
    brain->step(0.f, {}, ports);
    brain->step(0.f, {}, ports);
    const bool resumed = brain->resume_saved();
    const auto next = brain->location().cursor;
    std::cout << '\t' << saved.value_or(-1) << '\t' << (resumed && next < slots ? next : -1);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    amr::detmath::configure_fp();
    std::shared_ptr<const Image> image;
    {
        amr::Linker linker;
        std::string error;
        if (!host::load(linker, argv[1], {host::first_fight}, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        auto result = compile_level(linker, *linker.packages().back());
        if (!result.image) {
            std::fprintf(stderr, "%s\n", result.error.c_str());
            return 1;
        }
        image = std::move(result.image);
    }  // Run every fixture after the linked export objects have been freed.

    Images images{{host::first_fight, image}};
    std::cout << std::setprecision(9);
    std::string id, command;
    while (std::cin >> id >> command) {
        std::cout << id;
        const bool ok =
            command == "decision" ? authored(image, false) :
            command == "followup" ? authored(image, true) :
            command == "player-hit" ? player_hit() :
            command == "wait" ? wait() :
            command == "random" ? random_jump() :
            command == "exit" ? exit_boundary() :
            command == "continuation" ? continuation() :
            command == "attack" || command == "health" || command == "misc" ?
                runtime_fixture(images, argv[1], command) :
            command == "scale" ? distance_scale() : sphinx_boundary_fixture(command, *image);
        std::cout << '\n';
        if (!ok || !std::cin) {
            std::fprintf(stderr, "fixture failed to reach its expected boundary: %s\n", id.c_str());
            return 1;
        }
    }
}
