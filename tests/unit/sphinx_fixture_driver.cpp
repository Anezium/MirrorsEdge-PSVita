#include <cstdio>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "core/sphinx/compiler.h"
#include "core/detmath.h"
#include "host/sphinx_packages.h"
#include "sphinx_test_support.h"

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
            command == "scale" && distance_scale();
        std::cout << '\n';
        if (!ok || !std::cin) {
            std::fprintf(stderr, "fixture failed to reach its expected boundary: %s\n", id.c_str());
            return 1;
        }
    }
}
