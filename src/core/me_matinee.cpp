#include "me_matinee.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

#include "animtree.h"
#include "detmath.h"
#include "kismet.h"
#include "matinee.h"
#include "particle_source.h"
#include "stream.h"
#include "world.h"

namespace amr {
// The PC AnimTree reader accepts Float96 and Fixed48. Boat's Matinee
// routes also use uniform Fixed32. Keep those decoded clips with the level
// binding and use the shared quaternion decoder for the packed 11/11/10 keys.
bool me_read_fixed32(AnimSequenceSource source, AnimSequence& sequence, std::string& error) {
    auto fail = [&]() {
        error = "invalid v536 Fixed32 stream for " + sequence.name;
        return false;
    };
    sequence = std::move(source.metadata);
    if (source.package_version != 536 || sequence.key_format || sequence.trans_format != kAcfNone ||
        sequence.rot_format != kAcfFixed32NoW || sequence.track_count <= 0 ||
        size_t(sequence.track_count) != source.track_offsets.size()/4 || source.track_offsets.size()%4) return fail();
    Reader body(source.cooked.data(), source.cooked.size(), false);
    body.seek(source.tail);
    const auto bytes = body.u32();
    if (!body.ok() || bytes != body.remaining()) return fail();
    Reader r(body.here(), bytes, false);
    sequence.compressed_bytes = bytes;
    sequence.tracks.resize(sequence.track_count);
    for (size_t i = 0; i < sequence.tracks.size(); ++i) {
        auto& track = sequence.tracks[i];
        const auto* offsets = source.track_offsets.data() + 4*i;
        const int np = offsets[1], nq = offsets[3];
        if (size_t(offsets[0]) != r.pos() || np <= 0 || np > sequence.num_frames ||
            size_t(np) > r.remaining()/12) return fail();
        track.pos.resize(np);
        for (auto& v : track.pos) {
            v = {r.f32(), r.f32(), r.f32()};
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return fail();
        }
        if (size_t(offsets[2]) != r.pos() || nq <= 0 || nq > sequence.num_frames) return fail();
        if (nq == 1) {
            const float x = r.f32(), y = r.f32(), z = r.f32();
            if (!(x*x + y*y + z*z <= 1.001f)) return fail();
            track.rot.push_back(decode_quat_float96no(x,y,z));
        } else {
            r.skip(24); // multi-key rotation range
            if (size_t(nq) > r.remaining()/4) return fail();
            track.rot.resize(nq);
            for (auto& q : track.rot) q = decode_quat_fixed32no(r.u32());
        }
        sequence.key_bytes += size_t(np)*12 + (nq == 1 ? 12 : size_t(nq)*4);
    }
    if (!r.ok() || r.remaining()) return fail();
    sequence.pc_keys = sequence.ok = true;
    return true;
}

Object* me_matinee_clip(Object* group, Name name, const Object* mesh) {
    const bool first_person = me_first_person_rig(mesh);
    const auto sets = apt::property(group, "GroupAnimSets");
    // BeginAnimControl installs set zero in Mesh1p, set one in Mesh3p.
    // The clips can share a name and have different root orientations.
    for (int i = first_person ? std::min(1, sets.array().num) - 1 : sets.array().num - 1; i >= 0; --i) {
        const auto clips = apt::property(sets.element(i).object(), "Sequences");
        for (int j = 0; j < clips.array().num; ++j) {
            auto* clip = clips.element(j).object();
            if (clip && apt::property(clip, "SequenceName").as<Name>(PropKind::Name) == name)
                return clip;
        }
    }
    return nullptr;
}

MeGroupActors me_group_actors(Object* op) {
    MeGroupActors groups;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        const auto link = links.element(i);
        const auto desc = NameTable::lower(str_get(link.field("LinkDesc").as<ScriptArray>(PropKind::Str)));
        if (desc.empty()) continue;
        const auto vars = link.field("LinkedVariables");
        for (int j = 0; j < vars.array().num; ++j) {
            auto* var = vars.element(j).object();
            auto* actor = apt::is_a(var, "Actor") ? var : apt::property(var, "ObjValue").object();
            if (!apt::is_a(actor, "Actor")) continue;
            auto& actors = groups[desc];
            if (std::find(actors.begin(), actors.end(), actor) != actors.end()) continue;
            // Keep the original first actor for non-skeletal groups. Player
            // variables resolve separately at activation and never replace a rig.
            if (actors.empty()) actors.push_back(actor);
            else if (apt::is_a(actor, "SkeletalMeshActor") && !apt::is_a(actors.front(), "SkeletalMeshActor"))
                actors.front() = actor;
            else if (apt::is_a(actor, "SkeletalMeshActorMAT")) actors.insert(actors.begin(), actor);
            else if (apt::is_a(actor, "SkeletalMeshActor")) actors.push_back(actor);
        }
    }
    return groups;
}

Object* me_bone_parent(Object* actor) {
    auto* parent = apt::property(actor, "BaseSkelComponent").object();
    return parent && parent->outer == apt::property(actor, "Base").object() ? parent->outer : nullptr;
}

Object* me_cast_mesh(Object* component) {
    for (auto* c = component; c; c = c->archetype) {
        if (auto* mesh = apt::property(c, "SkeletalMesh").object()) return mesh;
        if (c == c->archetype) break;
    }
    return apt::property(component ? component->outer : nullptr, "ReplicatedMesh").object();
}

bool me_first_person_rig(const Object* mesh) {
    Name cine;
    return mesh && apt::existing_name("CINE_Female1p", &cine) && mesh->name == cine;
}

bool me_transparent_rig(Object* component, size_t material_count) {
    const auto overrides = apt::property(component, "Materials");
    Name transparent;
    if (!material_count || overrides.array().num < int(material_count) ||
        !apt::existing_name("M_Transparent", &transparent)) return false;
    for (size_t i = 0; i < material_count; ++i) {
        auto* material = overrides.element(int(i)).object();
        if (!material || material->name != transparent) return false;
    }
    return true;
}

bool MeMatineeCast::prepare(World& w, std::string& error) {
    if (!prepare_level(w, "Tutorial_p", error)) return false;
    if (!celeste_) {
        error = "SP00 Celeste has no bound Matinee tracks";
        return false;
    }
    return true;
}

bool MeMatineeCast::prepare_level(World& w, const std::string& name, std::string& error) {
    auto* runner = name == "Tutorial_p" ? w.linker().find("CH_Celeste.SK_Celeste") : nullptr;
    auto* matinee = w.kismet()->matinee();
    std::map<Object*, std::vector<Object*>> channels;
    for (const auto& target : matinee->skeletal_targets(name)) {
        auto& tracks = channels[target.actor]; // movement-only rigs need the bind pose
        if (!target.movement) tracks.push_back(target.track);
    }
    if (channels.empty()) return true;
    std::vector<Object*> children;
    for (auto* actor : w.actors()) {
        if (!actor || !actor->package || actor->package->name() != name) continue;
        if (me_bone_parent(actor)) children.push_back(actor);
    }
    // A visible skeletal child can ride an invisible track-driven carrier.
    // Only follow real Base links, never an orphaned BaseSkelComponent.
    for (auto* child : children)
        if (channels.count(w.get_object(child, "Base")) && apt::is_a(child, "SkeletalMeshActor"))
            channels.try_emplace(child);

    for (auto& channel : channels) {
        auto* actor = channel.first;
        if (!actor->package || actor->package->name() != name || !w.is_live(actor)) continue;
        auto* component = apt::property(actor, "SkeletalMeshComponent").object();
        if (!component || component->outer != actor || actors_.count(component)) continue;
        // Some authored connectors are empty anchors (e.g. the crow
        // flight in Cranes). Their movement remains owned by Matinee.
        if (!me_cast_mesh(component)) continue;
        MeMatineeActor binding;
        if (!binding.prepare(w, actor, component, channel.second, error)) return false;
        if (!binding.component()) continue;
        auto& live = actors_.emplace(component, std::move(binding)).first->second;
        if (!channel.second.empty()) matinee->register_anim_channel(actor);
        if (runner && live.mesh_asset_ == runner) celeste_ = &live;
    }
    for (auto* child : children) {
        auto* base = apt::property(child, "BaseSkelComponent").object();
        auto it = actors_.find(base);
        if (it == actors_.end() || it->second.level_ != name) continue;
        auto& links = it->second.bone_children_;
        if (std::find(links.begin(), links.end(), child) == links.end()) links.push_back(child);
    }
    // Resolve each attachment chain once, while level objects are valid.
    // A child may have animation tracks of its own (Scraper's helicopter).
    placement_order_.clear();
    std::unordered_set<Object*> visited;
    std::vector<MeMatineeActor*> chain;
    for (auto& entry : actors_) {
        auto* rig = &entry.second;
        if (rig->bone_children_.empty()) continue;
        chain.clear();
        while (visited.insert(rig->component_).second) {
            chain.push_back(rig);
            auto* actor = rig->component_->outer;
            if (!me_bone_parent(actor)) break;
            auto parent = actors_.find(apt::property(actor, "BaseSkelComponent").object());
            if (parent == actors_.end() || parent->second.level_ != rig->level_) break;
            rig = &parent->second;
        }
        placement_order_.insert(placement_order_.end(), chain.rbegin(), chain.rend());
    }
    return true;
}

void MeMatineeCast::drop(const std::string& name) {
    // Streaming sends this event after freeing the level's objects.
    placement_order_.erase(std::remove_if(placement_order_.begin(), placement_order_.end(),
        [&](const MeMatineeActor* rig) { return rig->level() == name; }), placement_order_.end());
    for (auto it = actors_.begin(); it != actors_.end();) {
        if (it->second.level() != name) { ++it; continue; }
        if (&it->second == celeste_) celeste_ = nullptr;
        if (&it->second == player_track_) end_player();
        it = actors_.erase(it);
    }
}

void MeMatineeCast::begin_player(Object* rig, Object* pawn) {
    player_track_ = find(apt::property(rig, "SkeletalMeshComponent").object());
    player_mesh_ = apt::property(pawn, "Mesh1p").object();
}

void MeMatineeCast::end_player() {
    player_track_ = nullptr;
    player_mesh_ = nullptr;
}

void MeMatineeCast::update(World& world) {
    for (auto& actor : actors_) actor.second.update(world);
    // Evaluate all channels before testing shared clips. The order of actor
    // pointers in the map must not introduce a one-frame lag on attachments.
    for (auto& entry : actors_) {
        auto& actor = entry.second;
        actor.shared_motion_ = player_track_ && player_mesh_ && &actor != player_track_ &&
            actor.sequence_ && actor.sequence_ == player_track_->sequence() &&
            world.get_object(actor.component_->outer, "Base") == player_mesh_->outer;
        if (actor.shared_motion_) actor.follow_player_bone();
    }
    for (auto* rig : placement_order_) rig->place_children(world);
}

const MeMatineeActor* MeMatineeCast::find(Object* component) const {
    const auto actor = actors_.find(component);
    return actor == actors_.end() ? nullptr : &actor->second;
}

const SkelMesh* MeMatineeCast::bind_mesh(const Object* asset) const {
    if (!asset) return nullptr;
    for (const auto& entry : actors_)
        if (entry.second.mesh_asset_ == asset) return &entry.second.mesh();
    return nullptr;
}

bool MeMatineeActor::prepare(World& w, Object* actor, Object* component,
                             const std::vector<Object*>& tracks, std::string& error) {
    if (!actor || !actor->package || !component || component->outer != actor) {
        error = "invalid Matinee actor or component owner";
        return false;
    }
    auto* mesh = me_cast_mesh(component);
    if (!load_skeletal_bind_pose(w.linker(), mesh, &mesh_, &error)) return false;
    if (me_transparent_rig(component, mesh_.materials.size()) && !me_first_person_rig(mesh)) return true;
    component_ = component;
    level_ = actor->package->name();
    mesh_asset_ = mesh;
    if (!mesh_matrix(w, placed_frame_)) {
        error = component->path() + ": invalid Matinee mesh frame";
        return false;
    }
    const auto* r = mesh_.rot_origin;
    placed_rotation_ = quat_mul(quat_from_rot(w.get_rot(component_->outer, "Rotation")),
        quat_mul(quat_from_rot(w.get_rot(component_, "Rotation")), quat_from_rot({r[0],r[1],r[2]})));
    for (const auto& bone : mesh_.bones) {
        pose_.push_back(bone.ref);
        bone_names_.push_back(names().make(bone.name));
    }
    for (auto* track : tracks) {
        if (!prepare_track(w.linker(), track, tracks, error)) {
            error = track->path() + ": " + error;
            return false;
        }
    }
    return true;
}

bool MeMatineeActor::prepare_track(Linker& lk, Object* track, const std::vector<Object*>& channels,
                                   std::string& error) {
    const auto keys = apt::property(track, "AnimSeqs");
    auto& out = tracks_[track];
    if (!out.empty()) return true;
    for (int i = 0; i < keys.array().num; ++i) {
        auto entry = keys.element(i);
        const auto name = entry.field("AnimSeqName").as<Name>(PropKind::Name);
        auto* clip = me_matinee_clip(track->outer, name, mesh_asset_);
        // Scraper's follow-up references the preceding group's player clip.
        // Never search unrelated rigs or fall through to the third-person set.
        if (!clip && me_first_person_rig(mesh_asset_)) {
            for (auto* other : channels) {
                if (other == track) continue;
                clip = me_matinee_clip(other->outer, name, mesh_asset_);
                if (clip) break;
            }
        }
        if (!clip) {
            error = "missing sequence " + names().str(name);
            return false;
        }
        const AnimSequence* decoded = nullptr;
        if (apt::property(clip, "RotationCompressionFormat").as<uint8_t>(PropKind::Byte) == kAcfFixed32NoW) {
            auto& local = fixed32_clips_[clip];
            if (!local.ok) {
                AnimSequenceSource source;
                if (!prepare_anim_sequence(clip, &source, &error) ||
                    !me_read_fixed32(std::move(source), local, error)) return false;
            }
            decoded = &local;
        } else {
            decoded = animtree_cached_sequence(lk, clip, error);
            if (!decoded) return false;
        }
        const auto& sequence = *decoded;
        const auto bones = apt::property(clip->outer, "TrackBoneNames");
        if (bones.array().num != int(sequence.tracks.size())) {
            error = "incompatible track names for " + sequence.name;
            return false;
        }
        Key key;
        key.sequence = decoded;
        key.bone_tracks.resize(mesh_.bones.size(), -1);
        for (int j = 0; j < bones.array().num; ++j) {
            const int bone = bone_index(bones.element(j).as<Name>(PropKind::Name));
            if (bone >= 0) key.bone_tracks[size_t(bone)] = j;
        }
        key.start = entry.field("StartTime").as<float>(PropKind::Float);
        key.first = entry.field("AnimStartOffset").as<float>(PropKind::Float);
        key.last = sequence.length - entry.field("AnimEndOffset").as<float>(PropKind::Float);
        key.rate = entry.field("AnimPlayRate").as<float>(PropKind::Float, 1.f);
        key.looping = entry.field("bLooping").flag();
        key.reverse = entry.field("bReverse").flag();
        if (!std::isfinite(key.start) || !std::isfinite(key.last) || !std::isfinite(key.rate) ||
            !(key.first >= 0 && key.first <= sequence.length) || !(key.rate > 0) ||
            (!out.empty() && key.start < out.back().start)) {
            error = "invalid Matinee key for " + sequence.name;
            return false;
        }
        out.push_back(std::move(key));
    }
    return true;
}

int MeMatineeActor::bone_index(Name name) const {
    const auto it = std::find(bone_names_.begin(), bone_names_.end(), name);
    return it == bone_names_.end() ? -1 : int(it - bone_names_.begin());
}

bool MeMatineeActor::mesh_matrix(World& w, Mat4& out) const {
    if (shared_motion_) {
        out = placed_frame_;
        return true;
    }
    const auto* r = mesh_.rot_origin;
    return animtree_mesh_matrix(w, component_, mesh_.mesh_origin, {r[0],r[1],r[2]}, out);
}

void MeMatineeActor::place_children(World& w) const {
    if (!w.is_live(component_->outer)) return;
    for (auto* child : bone_children_) {
        if (!w.is_live(child) || w.get_object(child, "Base") != component_->outer ||
            apt::property(child, "BaseSkelComponent").object() != component_) continue;
        BoneXform bone;
        if (!bone_transform(w, w.get_name(child, "BaseBoneName"), 0, bone)) continue;
        w.set_vec(child, "Location", xform_point(bone, w.get_vec(child, "RelativeLocation")));
        if (!w.get_bool(child, "bIgnoreBaseRotation")) {
            const auto offset = quat_from_rot(w.get_rot(child, "RelativeRotation"));
            w.set_rot(child, "Rotation", rot_from_quat(quat_mul(bone.rot, offset)));
        }
    }
}

bool MeMatineeActor::bone_transform(World& w, Name name, int space, BoneXform& out) const {
    int bone = bone_index(name);
    if (bone < 0) return false;
    out = pose_[size_t(bone)];
    if (space >= 2) return true;
    while ((bone = mesh_.bones[size_t(bone)].parent) >= 0)
        out = xform_mul(pose_[size_t(bone)], out);
    if (space == 0 && shared_motion_) {
        out.pos = mat4_point(placed_frame_, out.pos);
        out.rot = quat_mul(placed_rotation_, out.rot);
    } else if (space == 0) {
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

float me_clip_time(float first, float last, float elapsed, bool reverse, bool& looping) {
    // Office Kate's over-trimmed lead-in holds the first pose until the next key.
    if (last <= first) {
        looping = false;
        return first;
    }
    const float span = last - first;
    const float offset = looping ? detmath::fmod(elapsed, span) : std::min(elapsed, span);
    return reverse ? last - offset : first + offset;
}

// A prop based on the player moves with one of the player's bones: the Office
// paper is track 74 of Faith's clip. Its root then has the keys of a child
// bone. The root of any other prop is a root, whatever its track is: the Edge
// flags have theirs on track 21.
void MeMatineeActor::follow_player_bone() {
    if (root_track_ <= 0 || pose_.empty()) return;
    auto& pose = pose_[0];
    pose = mesh_.bones[0].ref;
    sample_track(sequence_->tracks[size_t(root_track_)], time_, sequence_->length, looping_,
                 &pose.pos, &pose.rot, sequence_->basis(size_t(root_track_)));
}

void MeMatineeActor::update(World& w) {
    auto* actor = component_->outer;
    if (tracks_.empty() || !w.is_live(actor)) return;
    float position = 0;
    const auto active = tracks_.find(w.kismet()->matinee()->anim_control(actor, position));
    if (active == tracks_.end() || active->second.empty()) return;
    const auto& keys = active->second;
    const auto* key = &keys.front();
    for (const auto& next : keys) {
        if (next.start > position) break;
        key = &next;
    }
    const float elapsed = std::max(0.f, position - key->start) * key->rate;
    sequence_ = key->sequence;
    looping_ = key->looping;
    root_track_ = key->bone_tracks.empty() ? -1 : key->bone_tracks[0];
    time_ = me_clip_time(key->first, key->last, elapsed, key->reverse, looping_);
    for (size_t i = 0; i < pose_.size(); ++i) {
        auto& pose = pose_[i];
        pose = mesh_.bones[i].ref;
        const int track = key->bone_tracks[i];
        if (track >= 0)
            sample_track(sequence_->tracks[size_t(track)], time_, sequence_->length, looping_,
                         &pose.pos, &pose.rot, sequence_->basis(i));
    }

    // Both the optional look button and the scripted demonstration use
    // TdLookAtPoints based on Celeste's skeleton. SetBase maintains Attached.
    const auto attached = apt::property(actor, "Attached");
    for (int i = 0; i < attached.array().num; ++i) {
        auto* point = attached.element(i).object();
        if (!w.is_live(point) || apt::property(point, "BaseSkelComponent").object() != component_)
            continue;
        const bool rider = point->is_a(w.pawn_class()) && w.get_object(point, "Base") == actor &&
                           w.get_byte(point, "Physics") == 0;
        if (!rider && !apt::is_a(point, "TdLookAtPoint")) continue;
        BoneXform bone;
        if (!bone_transform(w, w.get_name(point, "BaseBoneName"), 0, bone)) continue;
        w.set_vec(point, "Location", xform_point(bone, w.get_vec(point, "RelativeLocation")));
        if (rider) {
            const auto offset = quat_from_rot(w.get_rot(point, "RelativeRotation"));
            w.set_rot(point, "Rotation", rot_from_quat(quat_mul(bone.rot, offset)));
        }
    }
}
}  // namespace amr
