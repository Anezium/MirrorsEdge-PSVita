// A second view of the scene in one frame: a mirror, or a small picture from any point. docs/engine/ME-SECOND-VIEW.md.
//
// The view has a matrix of its own, a size of its own, and a list of triangles of its own: SceneLodStream::look() walks
// the same clusters as the main view, and leaves what that one has chosen alone.
#pragma once

#include "vita/camera.h"
#include "vita/scene_qualification.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <vector>

namespace amr { namespace vita {

struct Plane {
    float n[3]{};   // of length 1, to the side that is kept
    float d = 0;    // n . p = d on the plane
    float side(const float* p) const { return n[0]*p[0] + n[1]*p[1] + n[2]*p[2] - d; }
};

struct SecondView {
    float matrix[16]{};      // world to clip, for row vectors
    float eye[3]{};
    float focal = 0;         // pixels of a thing of 1 unit at the distance of 1 unit
    float zoom = 1;          // Camera::zoom
    float reach = 0;         // nothing that is wholly further from the eye than this is drawn, 0: no limit
    bool turned = false;     // the triangles turn the other way
    bool movers = true;      // false: only what never moves
    bool blended = true;     // false: only what covers what is behind it
    bool people = false;     // the characters and the crowd: those whose pose is made for this frame
};

inline bool invert(const float m[16], double out[16]) {
    double a[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r][c] = m[r*4+c];
        a[r][4+r] = 1;
    }
    for (int c = 0; c < 4; ++c) {
        int best = c;
        for (int r = c+1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[best][c])) best = r;
        if (!(std::fabs(a[best][c]) > 1e-12)) return false;
        for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[best][k]);
        const double one = 1/a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] *= one;
        for (int r = 0; r < 4; ++r) if (r != c) {
            const double f = a[r][c];
            if (f != 0) for (int k = 0; k < 8; ++k) a[r][k] -= f*a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) out[r*4+c] = a[r][4+c];
    return true;
}

// Moves the near side of the picture onto a plane of the world. Everything up to the old far side stays in the depth range.
// False when the eye is not behind the plane: such a side does not exist, and the matrix stays as it is.
inline bool clip_at(float m[16], const float eye[3], const Plane& plane) {
    double inverse[16];
    if (!(plane.side(eye) < 0) || !invert(m, inverse)) return false;
    const double world[4] = {plane.n[0], plane.n[1], plane.n[2], -plane.d};
    double clip[2]{};
    for (int k = 0; k < 2; ++k) for (int j = 0; j < 4; ++j) clip[k] += inverse[k*4+j]*world[j];
    // The corner of the far side that is the furthest from the plane.
    const double corner[4] = {clip[0] < 0 ? -1. : 1., clip[1] < 0 ? -1. : 1., 1, 1};
    double from = 0;
    for (int j = 0; j < 4; ++j) for (int k = 0; k < 4; ++k) from += corner[k]*inverse[k*4+j]*world[j];
    if (!(from > 0)) return false;
    for (int j = 0; j < 4; ++j) m[j*4+2] = float(2/from*world[j] - m[j*4+3]);
    return true;
}

// The picture of a camera of its own.
inline SecondView second_view(const Camera& camera, unsigned width, unsigned height) {
    SecondView v;
    const float aspect = float(width)/float(height);
    camera_view_projection(camera, aspect, v.matrix);
    v.eye[0] = camera.x, v.eye[1] = camera.y, v.eye[2] = camera.z;
    v.focal = float(height)/(2*std::tan(camera.fov_y*.5f));
    v.zoom = camera.zoom;
    return v;
}

// What `camera` sees in a mirror. A point of the mirror has the same place in this picture as in the one of the camera, so
// the surface reads the picture at its own place on the screen. `aspect` is that of the screen, whatever the size here.
inline SecondView mirrored_view(const Camera& camera, float aspect, unsigned height, const Plane& mirror) {
    SecondView v;
    float straight[16];
    camera_view_projection(camera, aspect, straight);
    const float at[3] = {camera.x, camera.y, camera.z};
    const float away = 2*mirror.side(at);
    for (int k = 0; k < 3; ++k) v.eye[k] = at[k] - away*mirror.n[k];
    // p -> p - 2 (n.p - d) n, then the matrix of the camera.
    double through[4]{};
    for (int c = 0; c < 4; ++c) for (int k = 0; k < 3; ++k) through[c] += double(mirror.n[k])*straight[k*4+c];
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) v.matrix[r*4+c] = float(straight[r*4+c] - 2*double(mirror.n[r])*through[c]);
        v.matrix[12+c] = float(straight[12+c] + 2*double(mirror.d)*through[c]);
    }
    clip_at(v.matrix, v.eye, mirror);
    v.focal = float(height)/(2*std::tan(camera.fov_y*.5f));
    v.zoom = camera.zoom;
    v.turned = true;
    return v;
}

// The list of one frame. The indices go straight to memory of the GPU: `room` is what it holds.
struct SecondList {
    uint16_t* indices = nullptr;
    size_t room = 0, used = 0;
    size_t wanted = 0;               // what the view asks for: above `room`, the rest is left out
    std::vector<SceneDraw> draws;    // first_index counts from `indices`, first_vertex from the vertices of the scene
    std::vector<float> centers;      // three for each draw
    void begin(uint16_t* at, size_t size) {
        indices = at, room = size, used = wanted = 0;
        draws.clear(), centers.clear();
    }
};

// A picture that the processor reads, a frame or two after it was asked for. A pixel is R, G, B, A, the top row first. Its
// linear light is xbox_gamma_to_linear_fast(value / 255) / exposure (lightmap_math.h): before the tone curve, cut at white.
struct SmallPicture {
    uint64_t id = 0;
    const uint8_t* pixels = nullptr;  // null: none yet
    unsigned width = 0, height = 0;
    float exposure = 1;
};
// Small pictures of 32 by 32 can be asked for. Before Renderer::init.
inline bool small_pictures = false;
// Lines of the picture of a mirror, 272 or 368. 0: the mirrors of the levels show nothing. Before Renderer::init.
inline unsigned mirror_lines = 0;
// The mirror that the last picture showed: who stands in front of it needs a pose, also behind the camera. The
// renderer writes it while the game makes the next frame, so the pose of who comes into a mirror is one or two pictures late.
class MirrorInSight {
public:
    void set(const std::optional<Plane>& plane) { std::lock_guard<std::mutex> hold(lock_); plane_ = plane; }
    std::optional<Plane> get() const { std::lock_guard<std::mutex> hold(lock_); return plane_; }
private:
    mutable std::mutex lock_;
    std::optional<Plane> plane_;
};
inline MirrorInSight mirror_in_sight;

// When a picture goes to the GPU again: a picture that is as good as the last costs nothing.
struct SecondPace {
    double seconds = 0;  // at least so long after the last one
    float moved = 0;     // and only once the eye went so far, 0: also when it stands still
    bool due(double now, const float eye[3]) const {
        if (!made) return true;
        if (now - last < seconds) return false;
        float d2 = 0;
        for (int k = 0; k < 3; ++k) d2 += (eye[k]-at[k])*(eye[k]-at[k]);
        return d2 >= moved*moved;
    }
    void done(double now, const float eye[3]) {
        made = true, last = now;
        std::memcpy(at, eye, sizeof at);
    }
    bool made = false;
    double last = 0;
    float at[3]{};
};

}} // namespace amr::vita
