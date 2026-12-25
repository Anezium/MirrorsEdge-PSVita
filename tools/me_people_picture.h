// Draws the people of a people file into a picture of me_path_view, by depth, with one of three lights.
#pragma once

#include "me_path_view.h"
#include "me_people_file.h"

namespace amr::me::path_view {

using CharacterTextures = std::function<const Chain*(const std::string&)>;

inline void add_people(const std::vector<Person>& people, PeopleLight way, const CharacterTextures& texture,
                       const View& view, Picture& out) {
    const float tx = std::tan(view.fov*3.14159265f/360), ty = tx*out.h/out.w;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float fwd[3] = {cy*cp, sy*cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy*sp, -sy*sp, cp};
    for (const auto& person : people) {
        const PeopleShading shade(person.light, way);
        struct Corner { float x, y, z, u, v; Vec3 n; };
        std::vector<Corner> seen;
        for (const auto& v : person.vertices) {
            const float q[3] = {v.x-view.eye[0], v.y-view.eye[1], v.z-view.eye[2]};
            const float z = q[0]*fwd[0] + q[1]*fwd[1] + q[2]*fwd[2];
            seen.push_back({((q[0]*right[0] + q[1]*right[1])/tx/z + 1)*out.w/2,
                            (1 - (q[0]*up[0] + q[1]*up[1] + q[2]*up[2])/ty/z)*out.h/2, z, half_to_float(v.u), half_to_float(v.v),
                            {v.nx/127.5f-1, v.ny/127.5f-1, v.nz/127.5f-1}});
        }
        for (const auto& s : person.sections) {
            const Chain* chain = s.texture.empty() ? nullptr : texture(s.texture);
            if (s.flags & vita::kAliceTranslucent) continue;
            for (uint32_t i = s.first; i + 2 < s.first + s.count; i += 3) {
                const Corner* c[3];
                for (int k = 0; k < 3; ++k) c[k] = &seen.at(person.indices.at(i+k));
                if (c[0]->z < 5 || c[1]->z < 5 || c[2]->z < 5) continue;
                const float area = (c[1]->x-c[0]->x)*(c[2]->y-c[0]->y) - (c[2]->x-c[0]->x)*(c[1]->y-c[0]->y);
                if (std::abs(area) < 1e-6f) continue;
                const int x0 = std::max(0, int(std::floor(std::min({c[0]->x, c[1]->x, c[2]->x}))));
                const int x1 = std::min(out.w-1, int(std::ceil(std::max({c[0]->x, c[1]->x, c[2]->x}))));
                const int y0 = std::max(0, int(std::floor(std::min({c[0]->y, c[1]->y, c[2]->y}))));
                const int y1 = std::min(out.h-1, int(std::ceil(std::max({c[0]->y, c[1]->y, c[2]->y}))));
                float du = 0, dv = 0;  // texture units over one pixel, the same for the whole triangle
                {
                    const float eu = std::hypot(c[1]->u-c[0]->u, c[2]->u-c[0]->u), ev = std::hypot(c[1]->v-c[0]->v, c[2]->v-c[0]->v);
                    const float size = std::sqrt(std::abs(area));
                    du = eu/size, dv = ev/size;
                }
                for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                    const float px = x+.5f, py = y+.5f;
                    float w[3];
                    w[1] = ((px-c[0]->x)*(c[2]->y-c[0]->y) - (c[2]->x-c[0]->x)*(py-c[0]->y))/area;
                    w[2] = ((c[1]->x-c[0]->x)*(py-c[0]->y) - (px-c[0]->x)*(c[1]->y-c[0]->y))/area;
                    w[0] = 1-w[1]-w[2];
                    if (w[0] < 0 || w[1] < 0 || w[2] < 0) continue;
                    float near_ = 0;
                    for (int k = 0; k < 3; ++k) near_ += w[k] /= c[k]->z;
                    const float z = 1/near_;
                    const size_t pixel = size_t(y)*out.w + x;
                    if (z >= out.depth[pixel]) continue;
                    float u = 0, v = 0, light[3]{}, texel[4] = {.55f, .55f, .55f, 1};
                    Vec3 n{};
                    for (int k = 0; k < 3; ++k) {
                        w[k] *= z;
                        u += w[k]*c[k]->u, v += w[k]*c[k]->v;
                        n.x += w[k]*c[k]->n.x, n.y += w[k]*c[k]->n.y, n.z += w[k]*c[k]->n.z;
                    }
                    if (chain) {
                        const float a[2] = {du, 0}, b[2] = {0, dv};
                        chain->sample(u, v, a, b, texel);
                    }
                    if ((s.flags & vita::kAliceMasked) && texel[3] < .5f) continue;
                    if (way == PeopleLight::Exact) shade(n, light, s.second);
                    else for (int k = 0; k < 3; ++k) {  // the console lights the corners
                        float one[3];
                        shade(c[k]->n, one, s.second);
                        for (int j = 0; j < 3; ++j) light[j] += w[k]*one[j];
                    }
                    for (int k = 0; k < 3; ++k)
                        out.rgb[pixel*3+k] = (chain && chain->srgb ? decode_srgb(texel[k]) : texel[k])*light[k];
                    out.depth[pixel] = z;
                    out.added[pixel] = out.covered[pixel] = 0;
                }
            }
        }
    }
}

} // namespace amr::me::path_view
