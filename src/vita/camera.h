// Free fly camera and the UE3-to-GXM matrix conversion.
//
// Coordinate conventions (documented in docs/VITA_RENDER.md):
//  * World is UE3: X forward, Y right, Z up, 1 unit = 1 cm. Rotators use
//    65536 units per turn; yaw turns about +Z, pitch +up, roll is ignored.
//  * The camera basis is right-handed: forward from yaw/pitch, right =
//    normalize(cross(world_up, forward)), up = cross(forward, right).
//  * A point is transformed with row vectors: clip = world * view * projection.
//    GXM clip space is OpenGL-style: x/y in [-1,1], z in [-1,1]; the viewport
//    maps it to the depth surface.
#pragma once

namespace amr {
namespace vita {

struct Camera {
    float x = 0, y = 0, z = 0;   // world position, UE units
    float yaw = 0, pitch = 0;    // radians
    float fov_y = 1.0471975512f; // 60 degrees
    float znear = 16.0f;         // UE units
    float zfar = 20000.0f;
};

// Rotator units to radians (65536 per turn).
inline float ue_rotator_to_radians(int rotator) {
    return float(rotator) * 3.14159265358979323846f / 32768.0f;
}

// Camera at the level's PlayerStart_0: location (36633, 2159, 116785.54),
// rotation (pitch 0, yaw -18944, roll 0), from REPORT-F.md.
void camera_at_player_start(Camera* camera);

// Applies a yaw/pitch delta and clamps pitch to +/- 89 degrees.
void camera_look(Camera* camera, float dyaw, float dpitch);

// Moves along the view (forward), horizontally right (strafe) and world up,
// in UE units. `dt` is seconds.
void camera_move(Camera* camera, float forward, float strafe, float up, float dt,
                 float speed);

// Row-major 4x4 world * view * projection for a viewport aspect ratio.
void camera_view_projection(const Camera& camera, float aspect, float out[16]);

}  // namespace vita
}  // namespace amr
