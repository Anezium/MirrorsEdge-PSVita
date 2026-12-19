#include "me_matinee.h"

#include <algorithm>
#include <utility>

#include "animtree.h"
#include "detmath.h"
#include "kismet.h"
#include "matinee.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
namespace {
Object* find_clip(Object* group, Name name) {
    const auto sets = apt::property(group, "GroupAnimSets");
    for (int i = sets.array().num - 1; i >= 0; --i) {
        const auto clips = apt::property(sets.element(i).object(), "Sequences");
        for (int j = 0; j < clips.array().num; ++j) {
            auto* clip = clips.element(j).object();
            if (clip && apt::property(clip, "SequenceName").as<Name>(PropKind::Name) == name)
                return clip;
        }
    }
    return nullptr;
}
}  // namespace

bool MeMatineeCast::prepare(World& w, std::string& error) {
    auto* runner = w.linker().find("CH_Celeste.SK_Celeste");
    auto* skeletal = w.linker().find_class("Engine.SkeletalMeshActor");
    for (auto* actor : w.actors()) {
        if (!actor || !actor->is_a(skeletal) || !actor->package || actor->package->name() != "Tutorial_p")
            continue;
        auto* component = apt::property(actor, "SkeletalMeshComponent").object();
        if (!component || component->outer != actor) continue;
        auto tracks = w.kismet()->matinee()->bind_anim_controls(actor);
        if (tracks.empty()) continue;
        auto& binding = actors_[component];
        if (!binding.prepare(w, component, tracks, error)) return false;
        if (runner && w.get_object(component, "SkeletalMesh") == runner) celeste_ = &binding;
    }
    if (!celeste_) {
        error = "SP00 Celeste has no bound Matinee tracks";
        return false;
    }
    return true;
}

void MeMatineeCast::update(World& world) {
    for (auto& actor : actors_) actor.second.update(world);
}

const MeMatineeActor* MeMatineeCast::find(Object* component) const {
    const auto actor = actors_.find(component);
    return actor == actors_.end() ? nullptr : &actor->second;
}

bool MeMatineeActor::prepare(World& w, Object* component, const std::vector<Object*>& tracks,
                             std::string& error) {
    component_ = component;
    auto* mesh = w.get_object(component, "SkeletalMesh");
    if (!load_skeletal_bind_pose(w.linker(), mesh, &mesh_, &error)) return false;
    for (const auto& bone : mesh_.bones) {
        pose_.push_back(bone.ref);
        bone_names_.push_back(names().make(bone.name));
    }
    for (auto* track : tracks) {
        if (!prepare_track(track, error)) {
            error = track->path() + ": " + error;
            return false;
        }
    }
    return true;
}

bool MeMatineeActor::prepare_track(Object* track, std::string& error) {
    const auto keys = apt::property(track, "AnimSeqs");
    auto& out = tracks_[track];
    if (!out.empty()) return true;
    for (int i = 0; i < keys.array().num; ++i) {
        auto entry = keys.element(i);
        const auto name = entry.field("AnimSeqName").as<Name>(PropKind::Name);
        auto* clip = find_clip(track->outer, name);
        if (!clip) {
            error = "missing sequence " + names().str(name);
            return false;
        }
        auto [it, fresh] = sequences_.try_emplace(clip);
        auto& sequence = it->second;
        if (fresh) {
            if (!load_anim_sequence(clip, &sequence, &error)) return false;
            // The AnimSet has more tracks than the render skeleton. Remap
            // once, keeping the bind pose for bones absent from this set.
            const auto bones = apt::property(clip->outer, "TrackBoneNames");
            if (bones.array().num != int(sequence.tracks.size())) {
                error = "incompatible track names for " + sequence.name;
                return false;
            }
            std::vector<AnimTrack> mapped(mesh_.bones.size());
            for (int j = 0; j < bones.array().num; ++j) {
                const int bone = bone_index(bones.element(j).as<Name>(PropKind::Name));
                if (bone >= 0) mapped[size_t(bone)] = std::move(sequence.tracks[size_t(j)]);
            }
            sequence.tracks.swap(mapped);
            sequence.track_count = int(sequence.tracks.size());
        }
        Key key;
        key.sequence = &sequence;
        key.start = entry.field("StartTime").as<float>(PropKind::Float);
        key.first = entry.field("AnimStartOffset").as<float>(PropKind::Float);
        key.last = sequence.length - entry.field("AnimEndOffset").as<float>(PropKind::Float);
        key.rate = entry.field("AnimPlayRate").as<float>(PropKind::Float, 1.f);
        key.looping = entry.field("bLooping").flag();
        key.reverse = entry.field("bReverse").flag();
        if (!(key.last > key.first) || !(key.rate > 0) || (!out.empty() && key.start < out.back().start)) {
            error = "invalid Matinee key for " + sequence.name;
            return false;
        }
        out.push_back(key);
    }
    return true;
}

int MeMatineeActor::bone_index(Name name) const {
    const auto it = std::find(bone_names_.begin(), bone_names_.end(), name);
    return it == bone_names_.end() ? -1 : int(it - bone_names_.begin());
}

bool MeMatineeActor::bone_transform(World& w, Name name, int space, BoneXform& out) const {
    int bone = bone_index(name);
    if (bone < 0) return false;
    out = pose_[size_t(bone)];
    if (space >= 2) return true;
    while ((bone = mesh_.bones[size_t(bone)].parent) >= 0)
        out = xform_mul(pose_[size_t(bone)], out);
    if (space == 0) {
        const auto& o = mesh_.mesh_origin;
        const auto* r = mesh_.rot_origin;
        const Quat basis = quat_from_rot({r[0], r[1], r[2]});
        out.pos = quat_rotate(basis, {out.pos.x + o.x, out.pos.y + o.y, out.pos.z + o.z});
        auto* actor = component_->outer;
        if (!animtree_component_to_world(w, component_, actor, &out.pos, false)) return false;
        const auto base = quat_mul(quat_from_rot(w.get_rot(actor, "Rotation")),
                                   quat_from_rot(w.get_rot(component_, "Rotation")));
        out.rot = quat_mul(base, quat_mul(basis, out.rot));
    }
    return true;
}

void MeMatineeActor::update(World& w) {
    auto* actor = component_->outer;
    if (!w.is_live(actor)) return;
    float position = 0;
    const auto active = tracks_.find(w.kismet()->matinee()->anim_control(actor, position));
    if (active == tracks_.end() || active->second.empty()) return;
    const auto& keys = active->second;
    const auto* key = &keys.front();
    for (const auto& next : keys) {
        if (next.start > position) break;
        key = &next;
    }
    const float span = key->last - key->first;
    float offset = std::max(0.f, position - key->start) * key->rate;
    offset = key->looping ? detmath::fmod(offset, span) : std::min(offset, span);
    time_ = key->reverse ? key->last - offset : key->first + offset;
    sequence_ = key->sequence;
    for (size_t i = 0; i < pose_.size(); ++i) {
        auto& pose = pose_[i];
        pose = mesh_.bones[i].ref;
        sample_track(sequence_->tracks[i], time_, sequence_->length, key->looping,
                     &pose.pos, &pose.rot, sequence_->basis(i));
    }

    // Both the optional look button and the scripted demonstration use
    // TdLookAtPoints based on Celeste's skeleton. SetBase maintains Attached.
    const auto attached = apt::property(actor, "Attached");
    for (int i = 0; i < attached.array().num; ++i) {
        auto* point = attached.element(i).object();
        if (!w.is_live(point) || !apt::is_a(point, "TdLookAtPoint") ||
            apt::property(point, "BaseSkelComponent").object() != component_) continue;
        BoneXform bone;
        if (bone_transform(w, w.get_name(point, "BaseBoneName"), 0, bone))
            w.set_vec(point, "Location", xform_point(bone, w.get_vec(point, "RelativeLocation")));
    }
}
}  // namespace amr
