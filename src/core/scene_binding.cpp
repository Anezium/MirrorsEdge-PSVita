#include "scene_binding.h"
#include "collision.h"
#include "linker.h"
#include "package.h"
#include "props.h"
#include "streaming.h"
#include "world.h"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace amr {
namespace {
bool flag(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    return p && o->props && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
bool fixed_local_pose(Object* o, const char* name, const float expected[3]) {
    Property* p=o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!p || !o->props) return true;
    if (p->pk!=PropKind::Struct || p->size()<12) return false;
    float v[3]; std::memcpy(v,o->props+p->offset,12);
    for(int k=0;k<3;++k) if(v[k]!=expected[k]) return false;
    return true;
}
bool supported_component(Object* c) {
    const float zero[3]={0,0,0}, one[3]={1,1,1};
    if (!fixed_local_pose(c,"Translation",zero) || !fixed_local_pose(c,"Rotation",zero) ||
        !fixed_local_pose(c,"Scale3D",one) || !fixed_local_pose(c->outer,"PrePivot",zero)) return false;
    Property* scale=c->cls->find_prop(names().make("Scale"));
    float value=1; if(scale && c->props) std::memcpy(&value,c->props+scale->offset,4);
    if(value!=1) return false;
    Property* base=c->outer->cls->find_prop(names().make("Base"));
    Object* parent=nullptr; if(base && c->outer->props) std::memcpy(&parent,c->outer->props+base->offset,sizeof parent);
    return !parent;
}
void actor_matrix(Object* o, float m[16]) {
    float s[3]; collision_actor_transform(o, m, s);
    for (int c=0;c<3;++c) for(int row=0;row<3;++row) m[4*c+row] *= s[c];
}
}
const char* scene_door_path() {
    return "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_0";
}
bool scene_binding_target(Object* c) {
    if (!c || !c->outer || !c->cls || names().str(c->cls->name) != "StaticMeshComponent") return false;
    if (c->package && c->package->summary().is_me())
        return c->outer->cls && c->outer->cls->name == names().make("InterpActor");
    return c->outer->path() == scene_door_path();
}
bool capture_scene_binding(Object* c, SceneBinding* out) {
    if (!out || !scene_binding_target(c) || !c->outer->outer) return false;
    // PC vertices already include the component-local pose and PrePivot.
    // A world-space actor delta moves that entire baked pose together.
    if ((!c->package || !c->package->summary().is_me()) && !supported_component(c)) return false;
    out->actor = c->outer->path(); out->component = c->path();
    out->level = c->outer->outer->path(); actor_matrix(c->outer, out->baked_actor);
    return true;
}
void scene_matrix_multiply(const float a[16], const float b[16], float out[16]) {
    float t[16] = {};
    for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        for(int k=0;k<4;++k) t[4*c+r] += a[4*k+r]*b[4*c+k];
    std::memcpy(out,t,sizeof t);
}
bool scene_binding_delta(const float b[16], const float live[16], float out[16]) {
    for(int i=0;i<16;++i) if(!std::isfinite(b[i]) || !std::isfinite(live[i])) return false;
    if (b[3]!=0 || b[7]!=0 || b[11]!=0 || b[15]!=1) return false;
    for(int a=0;a<3;++a) for(int c=a+1;c<3;++c) {
        float dot=0, na=0, nc=0;
        for(int r=0;r<3;++r) { dot+=b[4*a+r]*b[4*c+r]; na+=b[4*a+r]*b[4*a+r]; nc+=b[4*c+r]*b[4*c+r]; }
        if(std::fabs(dot)>1e-5f*std::sqrt(na*nc)) return false;
    }
    float inv[16] = {}; inv[15]=1;
    // Baked actor columns are orthogonal rotation axes times scale.
    for(int c=0;c<3;++c) {
        float norm=0; for(int r=0;r<3;++r) norm += b[4*c+r]*b[4*c+r];
        if(norm < 1e-12f) return false;
        for(int r=0;r<3;++r) inv[4*r+c]=b[4*c+r]/norm;
    }
    for(int r=0;r<3;++r) for(int c=0;c<3;++c) inv[12+r] -= inv[4*c+r]*b[12+c];
    scene_matrix_multiply(live, inv, out); return true;
}
std::vector<SceneBindingState> sync_scene_bindings(const std::vector<SceneBinding>& bs,
    World& w, const StreamingState* stream) {
    std::vector<SceneBindingState> states(bs.size());
    for(size_t i=0;i<bs.size();++i) {
        const auto& b=bs[i]; auto& s=states[i];
        Object* a=nullptr;
        // A PC package path also indexes templates and unloaded actors.
        // Confirm membership by pointer before using the linked object.
        if (w.linker().profile() == GameProfile::MirrorsEdge) {
            auto* linked = w.linker().find(b.actor);
            const auto& actors = w.actors();
            if (linked && std::find(actors.begin(), actors.end(), linked) != actors.end() &&
                linked->path() == b.actor) a = linked;
        }
        if (!a) {
            const auto short_name = b.actor.substr(b.actor.find_last_of('.') + 1);
            for (Object* candidate : w.actors())
                if (candidate && names().str(candidate->name)==short_name && candidate->path()==b.actor) { a=candidate; break; }
        }
        Object* c=nullptr;
        Property* cp=a && a->cls ? a->cls->find_prop(names().make("StaticMeshComponent")) : nullptr;
        if (cp && a->props && (cp->pk==PropKind::Component || cp->pk==PropKind::Object))
            std::memcpy(&c,a->props+cp->offset,sizeof c);
        Object* l=a ? a->outer : nullptr;
        if(!a || !c || !l || c->path()!=b.component || l->path()!=b.level || c->outer!=a || a->outer!=l || !scene_binding_target(c) ||
           !w.is_live(a) || !a->props || !c->props || !l->package) continue;
        if (!l->package->summary().is_me() && !supported_component(c)) continue;
        float live[16]; actor_matrix(a, live);
        s.resolved=scene_binding_delta(b.baked_actor,live,s.delta);
        const bool level_visible = !stream || (stream->is_loaded(l->package->name()) &&
                                                               stream->is_visible(l->package->name()));
        s.visible=s.resolved && level_visible && !flag(a,"bHidden") && !flag(a,"bDeleteMe") &&
            !flag(c,"HiddenGame");
    }
    return states;
}
}
