#include "vita/me_sp01_vita.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include "core/animtree.h"
#include "core/player.h"
#include "core/world.h"

namespace amr::vita {
namespace {

bool file_present(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return bool(in);
}

Object* first_person(World& w) {
    auto* player = w.local_player();
    auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
    if (!w.is_live(pawn)) return nullptr;
    auto* p = w.prop_of(pawn, "Mesh1p");
    Object* mesh = nullptr;
    if (p && p->pk == PropKind::Component) std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    return mesh && mesh->outer == pawn ? mesh : nullptr;
}

bool mesh_matrix(World& w, Object* component, Vec3 origin, Rot3 angles, Mat4& out) {
    const auto basis = quat_from_rot(angles);
    Vec3 columns[] = {{1,0,0}, {0,1,0}, {0,0,1}, origin};
    for (int i = 0; i < 4; ++i) {
        auto v = quat_rotate(basis, columns[i]);
        if (!animtree_component_to_world(w, component, component->outer, &v, i != 3)) return false;
        out.m[i*4] = v.x;
        out.m[i*4+1] = v.y;
        out.m[i*4+2] = v.z;
    }
    return true;
}

Object* skeletal_component(World& w, Object* actor) {
    for (const char* field : {"SkeletalMeshComponent", "Mesh"}) {
        auto* component = w.get_object(actor, field);
        if (component && component->outer == actor) return component;
    }
    return nullptr;
}

bool pt1_only_map(const std::string& name) {
    static const char* const names[] = {
        "Edge_Pt1_CS", "Edge_Pt1", "Edge_Pt1_Art", "Edge_Pt1_Lw",
        "Edge_Pt1_Bac", "Edge_Pt1_Bac2", "Edge_Pt1_Bac3", "Edge_Pt1_Spt", "Edge_Pt1_Aud",
    };
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

struct Sp01SkinSegment {
    const AliceMesh* mesh;
    const std::vector<Mat4>* palette;
    const std::vector<float>* normals;
    AliceDrawVertex* out;
    size_t count;
};

void skin_sp01_span(const Sp01SkinSegment* segments, size_t count, size_t lo, size_t hi) {
    size_t base = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& s = segments[i];
        const size_t b = std::max(lo, base), e = std::min(hi, base + s.count);
        if (b < e) alice_skin_vertices_range(*s.mesh, *s.palette, *s.normals, s.out, b - base, e - base);
        base += s.count;
    }
}

bool pt2_arrival(const std::string& name) {
    static const char* const names[] = {
        "Edge_Pt2", "Edge_Pt2_Art", "Edge_Pt2_Lw", "Edge_Pt2_Bac", "Edge_Pt2_Aud",
    };
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

}  // namespace

bool sp01_live_flag_present(const std::string& root) {
    return file_present(root + "/sp01_z0/live.flag");
}

void Sp01VitaCharacters::bind_celeste(World& w) {
    revision_ = w.actor_list_revision();
    celeste_ = nullptr;
    for (auto* actor : w.actors()) {
        auto* component = skeletal_component(w, actor);
        if (!component) continue;
        auto* mesh = w.get_object(component, "SkeletalMesh");
        if (mesh && mesh->path() == "CH_Celeste.SK_Celeste") {
            celeste_ = component;
            return;
        }
    }
}

bool Sp01VitaCharacters::load(World& w, const std::string& dir, std::string& error) {
    parts.resize(1);
    npcs.clear();
    visible.clear();
    if (!load_alice_mesh(dir + "/faith-upper.vsk", &upper, &error) ||
        !load_alice_mesh(dir + "/faith-lower.vsk", &parts[0], &error)) return false;
    const bool mesh_file = file_present(dir + "/celeste.vsk");
    const bool stand_file = file_present(dir + "/celeste-stand.van");
    if (mesh_file != stand_file) {
        error = "incomplete optional Celeste rig";
        return false;
    }
    if (mesh_file) {
        npcs.resize(1);
        visible.assign(1, 0);
        if (!load_alice_mesh(dir + "/celeste.vsk", &npcs[0], &error) ||
            !load_alice_anim(dir + "/celeste-stand.van", &stand_, &error)) return false;
        if (npcs[0].bones.size() != 102 || stand_.tracks.size() != npcs[0].bones.size()) {
            error = "SP01 Celeste rig mismatch";
            return false;
        }
    }
    bind_celeste(w);
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    if (!mesh || mesh->bones.size() != upper.bones.size() || parts[0].bones.size() != upper.bones.size()) {
        error = "SP01 first-person rig or actor mismatch";
        return false;
    }
    for (size_t i = 0; i < mesh->bones.size(); ++i) {
        for (const auto* m : {&upper, &parts[0]}) {
            if (m->bones[i].name != mesh->bones[i].name || m->bones[i].parent != mesh->bones[i].parent) {
                error = "incompatible SP01 first-person bone " + std::to_string(i);
                return false;
            }
        }
    }
    workers_ = std::make_unique<SkinWorkers>(2);
    return true;
}

bool Sp01VitaCharacters::capture(World& w) {
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    if (!mesh || !tree->live_render_bones(&pose_) || pose_.size() != upper.bones.size()) return false;
    const auto* r = mesh->rot_origin;
    if (!mesh_matrix(w, component, mesh->mesh_origin, {r[0],r[1],r[2]}, placement_)) return false;
    if (npc_available()) {
        if (revision_ != w.actor_list_revision()) bind_celeste(w);
        visible[0] = celeste_ && w.actor_render_visible(celeste_->outer) &&
                     !w.get_bool(celeste_->outer, "bHidden") && !w.get_bool(celeste_, "HiddenGame");
        npc_time_ = float(w.time());
        return !visible[0] || mesh_matrix(w, celeste_, {0,94,0}, {0,-16384,16384}, npc_placement_);
    }
    return true;
}

bool Sp01VitaCharacters::skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc) {
    if (!arms || !legs || pose_.empty()) return false;
    palette_.resize(pose_.size());
    for (size_t i = 0; i < pose_.size(); ++i)
        palette_[i] = mat4_mul(placement_, mat4_mul(mat4_from_xform(pose_[i]), upper.bones[i].inv_bind));
    alice_normal_palette(palette_, &normals_);
    Sp01SkinSegment segments[3] = {
        {&upper, &palette_, &normals_, arms, upper.vertices.size()},
        {&parts[0], &palette_, &normals_, legs, parts[0].vertices.size()},
        {},
    };
    size_t count = 2;
    if (npc_available() && visible[0]) {
        if (!npc) return false;
        alice_pose(npcs[0], stand_, npc_time_, true, false, &npc_pose_);
        alice_skin_palette(npcs[0], npc_pose_, npc_placement_, &npc_palette_);
        alice_normal_palette(npc_palette_, &npc_normals_);
        segments[count++] = {&npcs[0], &npc_palette_, &npc_normals_, npc, npcs[0].vertices.size()};
    }
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) total += segments[i].count;
    const size_t half = total / 2;
    workers_->run_auxiliary([&] { skin_sp01_span(segments, count, 0, half); },
                            [&] { skin_sp01_span(segments, count, half, total); });
    return true;
}

Sp01VitaSession::~Sp01VitaSession() {
    story_.reset();
    audio_.shutdown();
}

bool Sp01VitaSession::boot(const Sp01VitaOptions& options, std::string& error) {
    if (story_ || !runtime_.linker.packages().empty()) {
        error = "SP01 adapter boot requires a fresh session";
        return false;
    }
    if (options.root.empty() || (options.language != "FRA" && options.language != "INT")) {
        error = "SP01 adapter requires a data root and FRA/INT";
        return false;
    }
    stage_ = options.stage.empty() ? options.root + "/sp01_z0" : options.stage;
    try {
        levels_ = sp01::read_levels(stage_ + "/zone0.levels");
        sp01::boot(runtime_, options.root, stage_ + "/plain", levels_, options.language);
        if (!read_me_post(runtime_.linker, "Edge_p", post_, error)) return false;
        story_ = std::make_unique<sp01::Session>(runtime_);
        if (!audio_.init(stage_ + "/audio/" + options.language)) {
            error = "SP01 audio open failed: " + std::to_string(audio_.stats().output.open_error);
            return false;
        }
        story_->prepare(levels_, stage_);
        if (options.hud)
            story_->enable_hud(options.language == "FRA" ? MeHudLanguage::FRA : MeHudLanguage::INT);
        if (!audio_.bind()) {
            auto* mix = audio_instance(*runtime_.vm);
            error = "SP01 audio bind failed: " + (mix ? mix->error() : std::string("missing mixer"));
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool Sp01VitaSession::start(std::string& error) {
    if (!story_ || started_) {
        error = "SP01 story is not prepared";
        return false;
    }
    try {
        const auto game = story_->start();
        if (!game.error.empty() || !game.pawn) {
            error = game.error.empty() ? "SP01 login produced no pawn" : game.error;
            return false;
        }
        started_ = true;
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

void Sp01VitaSession::tick_hud(float dt) {
    auto* target = hud();
    if (!target || !std::isfinite(dt) || dt <= 0) return;
    hud_ms_ += double(dt) * 1000.;
    const auto elapsed = uint32_t(hud_ms_);
    hud_ms_ -= elapsed;
    target->tick(elapsed);
}

bool Sp01VitaSession::tick_pad(const PadSample& sample) {
    if (!started_) return false;
    const bool active = story_->tick(sample);
    if (active) tick_hud(sample.dt);
    poll_stream_events();
    return active;
}

bool Sp01VitaSession::player_view(PlayerCameraPOV& view, std::string& error) const {
    if (!story_) {
        error = "missing SP01 story";
        return false;
    }
    return story_->player_view(view, error);
}

float Sp01VitaSession::near_clip() const {
    return story_ ? story_->near_clip() : 10.f;
}

MeHudAction Sp01VitaSession::press_hud(MeHudKey key) {
    if (!story_) throw std::logic_error("missing SP01 story");
    return story_->press_hud(key);
}

void Sp01VitaSession::set_checkpoint_observer(sp01::Session::CheckpointObserver observer) {
    if (!story_) throw std::logic_error("missing SP01 story");
    story_->set_checkpoint_observer(std::move(observer));
}

void Sp01VitaSession::set_stream_observer(std::function<void(const StreamingEvent&)> observer) {
    stream_observer_ = std::move(observer);
}

void Sp01VitaSession::poll_stream_events() {
    if (!story_ || !stream_observer_) return;
    while (stream_cursor_ < story_->changes.size()) {
        const auto event = story_->changes[stream_cursor_++];
        stream_observer_(event);
    }
}

const std::vector<SceneBindingState>& Sp01VitaSession::sync_bindings(SceneBindingPlan& plan) {
    if (!story_ || !story_->streaming) throw std::logic_error("missing SP01 streaming world");
    const auto& states = plan.sync(story_->scene.world, &story_->streaming->state());
    mover_bindings_ = states.size();
    resolved_movers_ = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.resolved; }));
    visible_movers_ = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.visible; }));
    return states;
}

bool Sp01VitaSession::bindings_complete() const {
    return mover_bindings_ && mover_bindings_ == resolved_movers_;
}

Sp01VitaTelemetry Sp01VitaSession::telemetry() const {
    Sp01VitaTelemetry out;
    out.mover_bindings = mover_bindings_;
    out.resolved_movers = resolved_movers_;
    out.visible_movers = visible_movers_;
    if (!story_) return out;
    out.linker_graph_bytes = runtime_.linker.memory_report().accounted();
    out.collision_bytes = story_->scene.collision.stats().bytes;
    out.movement_volume_bytes = story_->scene.volumes.stats().bytes;
    if (started_) out.checkpoint = story_->active_checkpoint();
    if (auto* info = story_->scene.world.world_info(); info && info->package) {
        out.active_maps.push_back(info->package->name());
        out.visible_maps.push_back(info->package->name());
    }
    if (story_->streaming) {
        for (const auto& level : story_->streaming->state().levels()) {
            const bool wants = story_->streaming->state().wants_loaded(level.name);
            if (level.loaded) {
                out.active_maps.push_back(level.name);
                if (level.visible) out.visible_maps.push_back(level.name);
                if (pt1_only_map(level.name)) ++out.pt1_resident;
                if (pt2_arrival(level.name)) ++out.pt2_arrivals_resident;
                if (!wants) out.pending_unloads.push_back(level.name);
            } else if (level.pending || wants) {
                out.pending_loads.push_back(level.name);
            }
        }
    }
    const auto audio = audio_.stats();
    out.audio_frames_submitted = audio.output.frames_submitted;
    out.audio_frames_queued = audio.output.frames_queued;
    out.audio_voices = audio.active_voices;
    return out;
}

bool Sp01VitaSession::load_characters(std::string& error) {
    if (!started_) {
        error = "SP01 characters require a started story";
        return false;
    }
    return characters_.load(story_->scene.world, stage_ + "/scene/characters", error);
}

bool Sp01VitaSession::capture_characters(std::string& error) {
    if (!started_) {
        error = "SP01 characters require a started story";
        return false;
    }
    if (!characters_.capture(story_->scene.world)) {
        error = "SP01 character pose capture failed";
        return false;
    }
    return true;
}

}  // namespace amr::vita
