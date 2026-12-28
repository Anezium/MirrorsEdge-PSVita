#pragma once
// Optional scene material data. Old scenes have no suffix and use the original vertex and fragment programs.
#include "vita/water_sheet.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace amr::vita {
inline bool moving_surfaces = false;
inline bool distortion = false;

struct SurfaceMotion {
    float u=0, v=0, speed=0, cx=0, cy=0, aspect=1;
    bool active() const { return u || v || speed; }
    // Rotate in the original coordinate system even if the bake tiled the two axes differently.
    std::array<float,8> rows(double time) const {
        const double x=time*u, y=time*v;
        const float c=float(std::cos(time*speed)), s=float(std::sin(time*speed));
        return {c,-s*aspect, cx*(1-c)+cy*s*aspect+float(x-std::floor(x)),0,
                s/aspect,c, cy*(1-c)-cx*s/aspect+float(y-std::floor(y)),0};
    }
};

struct SurfaceEffect {
    SurfaceMotion motion;
    std::shared_ptr<const WaterSheet> water;
    static constexpr int side=32;
    static constexpr int bytes=side*side*2;
    std::vector<uint8_t> field; // signed XY around code 128
    float scale=0;
    float tiles_u=1, tiles_v=1, pan_u=0, pan_v=0;
    bool bends() const { return scale>0 && field.size()==bytes; }
    std::array<float,4> sample(double time) const {
        const double x=time*pan_u, y=time*pan_v;
        return {tiles_u,tiles_v,float(x-std::floor(x)),float(y-std::floor(y))};
    }
    static bool pass(bool enabled, bool visible, bool scaled, int reserved) {
        return enabled && visible && scaled && reserved+2<=16;
    }
};

// The same length-delimited material record travels through VSC and the level pack. Strip the
// optional suffix before look, binding and Runner Vision matching. No additional stream or sampler
// is needed by an ordinary draw.
inline std::string surface_name(const std::string& path, const std::shared_ptr<const SurfaceEffect>& effect) {
    if (!effect) return path;
    if (effect->water) return path + effect->water->suffix();
    const auto& d=*effect;
    const auto& m=d.motion;
    char tag[256];
    std::snprintf(tag,sizeof tag,"@uv1:%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g:",
                  m.u,m.v,m.speed,m.cx,m.cy,m.aspect,d.scale,d.tiles_u,d.tiles_v,d.pan_u,d.pan_v);
    std::string out=path+tag;
    constexpr char digits[]="0123456789abcdef";
    for (auto v : d.field) { out+=digits[v>>4]; out+=digits[v&15]; }
    return out;
}

inline bool read_surface(std::string& name, std::shared_ptr<const SurfaceEffect>& effect,
                         bool move, bool bend) {
    if (const auto at = name.rfind("@water1,"); at != std::string::npos) {
        auto sheet = std::make_shared<WaterSheet>();
        if (!sheet->read(name.c_str() + at + 7)) return false;
        auto surface = std::make_shared<SurfaceEffect>();
        surface->water = std::move(sheet);
        effect = std::move(surface);
        name.resize(at);
        return true;
    }
    const auto at=name.rfind("@uv1:");
    if (at==std::string::npos) return true;
    if (!move && !bend) { name.resize(at); return true; }
    SurfaceEffect d;
    auto& m=d.motion;
    const char* text=name.c_str()+at+5;
    int n=0;
    if (std::sscanf(text,"%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f:%n",&m.u,&m.v,&m.speed,&m.cx,&m.cy,&m.aspect,
                    &d.scale,&d.tiles_u,&d.tiles_v,&d.pan_u,&d.pan_v,&n)!=11 || !n || !m.aspect || d.scale<0) return false;
    for (float v : {m.u,m.v,m.speed,m.cx,m.cy,m.aspect,d.scale,d.tiles_u,d.tiles_v,d.pan_u,d.pan_v})
        if (!std::isfinite(v)) return false;
    if (name.size()!=at+5+n+(d.scale>0 ? 2*SurfaceEffect::bytes : 0)) return false;
    if (!move) m={};
    if (bend && d.scale>0) {
        const auto digit=[](char c){ return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1; };
        for (int i=0;i<SurfaceEffect::bytes;++i) {
            const int a=digit(text[n++]), b=digit(text[n++]);
            if (a<0 || b<0) return false;
            d.field.push_back(uint8_t(16*a+b));
        }
    } else d.scale=0;
    if (m.active() || d.bends()) effect=std::make_shared<SurfaceEffect>(std::move(d));
    name.resize(at);
    return true;
}
// Texture indices are local to the cooked scene. Resolve all five once at load.
template<class Slot>
inline void map_water(std::shared_ptr<const SurfaceEffect>& surface, Slot slot) {
    if (!surface || !surface->water) return;
    auto mapped = std::make_shared<SurfaceEffect>(*surface);
    auto water = std::make_shared<WaterSheet>(*surface->water);
    for (auto& i : water->image) i = slot(i);
    mapped->water = std::move(water);
    surface = std::move(mapped);
}

inline bool unpack_surface(std::string& name, std::shared_ptr<const SurfaceEffect>& effect) {
#ifdef ME_VITA
    return read_surface(name,effect,moving_surfaces,distortion);
#else
    return read_surface(name,effect,true,true);
#endif
}
} // namespace amr::vita
