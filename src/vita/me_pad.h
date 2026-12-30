#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/me_parkour.h"
#include "core/player.h"

namespace amr::vita {

// sceCtrlPeekBufferPositive layout. Use the same physical levels on the host
// and device so a replay includes the menu edges and stick sensitivity.
namespace me_key {
constexpr uint32_t select = 1, start = 8, up = 16, right = 32, down = 64, left = 128;
constexpr uint32_t l = 256, r = 512, triangle = 4096, circle = 8192, cross = 16384, square = 32768;
constexpr uint32_t all = select | start | up | right | down | left | l | r | triangle | circle | cross | square;
}  // namespace me_key

inline bool me_can_touch(const MeHud& hud, const MeMenus* menus, bool paused, bool was_paused, bool film) {
    return hud.grip_enabled() && !paused && !was_paused && !hud.state().covered && !film &&
           !(menus && menus->blocks_gameplay_input());
}

// Read the active area supplied by the device, including its vertical offset.
// Keep the middle tenth neutral. Samples outside the panel never press a key.
enum MeRearButton : uint32_t { rear_l2 = 1, rear_r2 = 2 };
template<class Panel, class Report, size_t N>
uint32_t rear_buttons(const Panel& panel, unsigned count, const Report (&reports)[N]) {
    const int width = panel.maxAaX - panel.minAaX;
    if (width <= 0 || panel.maxAaY <= panel.minAaY || count > N) return 0;
    uint32_t keys = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto& point = reports[i];
        if (point.x < panel.minAaX || point.x > panel.maxAaX ||
            point.y < panel.minAaY || point.y > panel.maxAaY) continue;
        const int x = (point.x - panel.minAaX) * 20;
        if (x < width * 9) keys |= rear_l2;
        if (x > width * 11) keys |= rear_r2;
    }
    return keys;
}

// A peek overlaps previous frames. Start with the current level only so
// opening play never replays touches made in a menu. The driver timestamp
// is unsigned and can wrap. Keep a completed tap for one game tick only.
class MeRearHistory {
public:
    static constexpr int depth = 8;
    void restart() {
        // STOP need not flush the device buffer. Keep the last timestamp.
        held_ = delivered_ = again_ = 0;
        first_ = true;
    }
    int requested() const { return first_ ? 1 : depth; }
    uint32_t again() const { return again_; }

    template<class Panel, class Sample, size_t N>
    uint32_t read(const Panel& panel, const Sample (&data)[N], int count) {
        again_ = 0;
        if (count <= 0 || size_t(count) > N) {
            held_ = delivered_ = 0;
            return 0;
        }
        const bool reversed = newer(data[0].timeStamp, data[count - 1].timeStamp);
        uint32_t pressed = 0;
        for (int i = first_ ? count - 1 : 0; i < count; ++i) {
            const auto& sample = data[reversed ? count - 1 - i : i];
            if (initialized_ && !newer(sample.timeStamp, last_)) continue;
            const auto keys = rear_buttons(panel, sample.reportNum, sample.report);
            pressed |= keys & ~held_;
            held_ = keys;
            last_ = sample.timeStamp;
            initialized_ = true;
            first_ = false;
        }
        again_ = delivered_ & pressed;
        delivered_ = held_ | pressed;
        return delivered_;
    }

private:
    static bool newer(uint64_t a, uint64_t b) {
        return a != b && (a - b) < (uint64_t{1} << 63);
    }
    uint64_t last_ = 0;
    uint32_t held_ = 0, delivered_ = 0, again_ = 0;
    bool initialized_ = false, first_ = true;
};

// One owner per live scene. A failed start stays inert until the next
// transition to gameplay. Early exits from the scene also stop sampling.
template<class Device>
class MeRearTouch {
public:
    explicit MeRearTouch(Device& device) : device_(device) {}
    MeRearTouch(const MeRearTouch&) = delete;
    MeRearTouch& operator=(const MeRearTouch&) = delete;
    ~MeRearTouch() { poll(false); }

    uint32_t poll(bool enabled) {
        if (enabled != enabled_) {
            enabled_ = enabled;
            if (active_) device_.stop();
            active_ = enabled && device_.start();
        }
        return active_ ? device_.peek() : 0u;
    }
private:
    Device& device_;
    bool enabled_ = false, active_ = false;
};

// Count sustained pressure without movement. A wedged pawn can alternate
// Walking and Falling every tick on the same edge. Real falls and respawns
// reset the window through displacement or loss of control.
struct MeStallMonitor {
    float held = 0, longest = 0;
    Vec3 origin{};
    int last_move = -1;

    bool update(const PadSample& sample, Vec3 from, Vec3 to, int move, int physics, bool controlled) {
        const bool grounded = physics == 1;
        const bool falling = physics == 2 && move == 2;
        const bool transition = (last_move == 1 && move == 2) || (last_move == 2 && move == 1);
        const bool changed = last_move != move && !transition;
        last_move = move;
        if (held == 0) origin = from;
        const float dx = to.x - origin.x, dy = to.y - origin.y;
        if (!controlled || (!grounded && !falling) || changed ||
            dx*dx + dy*dy >= 25.f || std::abs(to.z - origin.z) >= 5.f ||
            (std::abs(sample.lx - 128) < 40 && std::abs(sample.ly - 128) < 40)) {
            held = 0;
            return false;
        }
        const float before = held;
        held += sample.dt;
        longest = std::max(longest, held);
        return before < .5f && held >= .5f;
    }
};

template<class Sample>
struct MePad {
    MeLivePad<Sample> input;
    uint32_t previous_stick = 0;
    // MEP1/2 store physical levels from before the Circle/Right exchange.
    // Keep menu events raw and translate only the gameplay levels and taps.
    bool legacy_replay = false;

    template<class Press>
    void menu(bool was_paused, Press press) {
        const auto& pad = input.last;
        uint32_t stick = 0;
        if (pad.ly < 48) stick |= me_key::up;
        else if (pad.ly > 208) stick |= me_key::down;
        if (pad.lx < 48) stick |= me_key::left;
        else if (pad.lx > 208) stick |= me_key::right;
        const uint32_t pressed = input.pressed;
        const uint32_t nav = pressed | (stick & ~previous_stick);
        previous_stick = stick;
        // DefaultInput GBA_Pause and GBA_InGameMenu are release commands.
        // Observe quick taps inside the same history without replaying them.
        if (input.released & me_key::start) press(MeHudKey::Start);
        else if (input.released & me_key::select) press(MeHudKey::Select);
        else if (was_paused) {
            if (pressed & me_key::cross) {
                input.menu_consumed |= me_key::cross;
                press(MeHudKey::Cross);
            } else if (pressed & me_key::circle) {
                input.menu_consumed |= me_key::circle;
                press(MeHudKey::Circle);
            } else if (nav & me_key::up) press(MeHudKey::Up);
            else if (nav & me_key::down) press(MeHudKey::Down);
            else if (nav & me_key::left) press(MeHudKey::Left);
            else if (nav & me_key::right) press(MeHudKey::Right);
        }
    }

    PadSample gameplay(float dt, bool paused, bool was_paused, const MeProfile* profile,
                       bool sticks_swapped = false, uint32_t rear = 0, uint32_t rear_again = 0) {
        auto pad = input.last;
        if (sticks_swapped) {  // before the sensitivity, which is for the stick that looks
            std::swap(pad.lx, pad.rx);
            std::swap(pad.ly, pad.ry);
        }
        PadSample sample;
        sample.dt = std::clamp(dt, 1.f / 240.f, .05f);
        sample.lx = pad.lx;
        sample.ly = pad.ly;
        sample.rx = pad.rx;
        sample.ry = pad.ry;
        // With the menus of the PC, TdPlayerInput.PlayerInput gets both options and does this itself.
        if (profile && !me_real_menus) shape_look_stick(sample.rx, sample.ry, profile->look_sensitivity, profile->invert_y);
        const uint32_t buttons = input.gameplay(paused, was_paused);
        const bool grip = !legacy_replay && profile && profile->grip_rear_touch;
        sample.grip_rear_touch = grip;
        if (paused || was_paused) rear = 0;
        sample.buttons = game_keys(buttons, grip, rear, legacy_replay);
        sample.again = game_keys(input.again, grip, rear_again & rear, legacy_replay);
        return sample;
    }

    static uint32_t game_keys(uint32_t buttons, bool grip = false, uint32_t rear = 0, bool legacy = false) {
        uint32_t keys = 0;
        if (buttons & me_key::l) keys |= MeL1;
        if (grip) {
            if (buttons & me_key::r) keys |= MeR1;
            if (rear & rear_l2) keys |= MeL2;
            if (rear & rear_r2) keys |= MeSquare;
            if (buttons & me_key::square) keys |= MeR2;
            if (buttons & me_key::circle) keys |= MeCircle;
        } else {
            if (buttons & me_key::r) keys |= MeL2;
            if (buttons & me_key::circle) keys |= legacy ? MeCircle : MeR1;
            if (buttons & me_key::right) keys |= legacy ? MeR1 : MeCircle;
            if (buttons & me_key::left) keys |= MeR2;
            if (buttons & me_key::square) keys |= MeSquare;
        }
        if (buttons & me_key::cross) keys |= MeCross;
        if (buttons & me_key::triangle) keys |= MeTriangle;
        if (buttons & me_key::up) keys |= MeUp;
        return keys;
    }
};

}  // namespace amr::vita
