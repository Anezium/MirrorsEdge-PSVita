#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <string_view>
#include <variant>
#include <vector>

#include "cache_hash.h"

namespace amr {

using UiMovie = uint32_t;
using UiValue = std::variant<std::monostate, bool, int32_t, float, std::string>;
enum class UiEdge : uint8_t { Down, Up };
enum class UiChannel : uint8_t { External, Command };
enum class UiAsset : uint8_t {
    Unknown, Hud, Journal, WeaponFound, Dodge, ShrinkSense, Vents, VorpalBlade,
    FloatCycle, PepperGrinder, Snouts, ClockBombCombat, BlockUmbrella,
    ClockBombBreakableWall, AimingSwitch, Hysteria, ClockBombPressurePad
};

UiAsset ui_asset(std::string_view name);
const char* ui_asset_name(UiAsset asset);

struct UiHud {
    int health = 0, health_max = 0, teeth = 0, weapon = -1;
    bool visible = true, london = false;
};

struct UiView {
    UiAsset asset;
    int page;
    int outgoing_page;
    float alpha, outgoing_alpha, slide, base_alpha;
    UiHud hud;
};

class UiRuntime {
public:
    using Receiver = std::function<UiValue(UiMovie, UiChannel, const char*,
                                           std::initializer_list<UiValue>)>;
    explicit UiRuntime(Receiver receiver = {}) : receiver_(std::move(receiver)) {}

    // Stable movie instance IDs are supplied by the owning World. A movie can
    // be reopened under the same ID once its previous instance has closed.
    bool open(UiMovie id, UiAsset asset, bool focus, bool capture, std::string_view identity = {});
    bool close(UiMovie id);
    bool focus(UiMovie id, bool focused, bool capture);
    bool pause(UiMovie id, bool paused);
    bool invoke(UiMovie id, std::string_view method, const UiValue& arg = {},
                const UiValue& second = {});
    bool key(UiEdge edge, int code);
    void tick();
    void finish_weapon_tutorial(UiMovie id);
    UiMovie focused() const;
    bool captures() const;
    int page(UiMovie id) const;
    bool listening(UiMovie id) const;
    std::vector<UiView> views() const;
    uint64_t event_digest() const { return event_count_ ? events_.digest() : 0; }
    uint64_t event_count() const { return event_count_; }
    uint64_t now() const { return tick_; }

private:
    struct Movie {
        UiAsset asset = UiAsset::Unknown;
        uint64_t age = 0, entered = 0, exited = 0, page_changed = 0, callout_epoch = 0;
        int page = 0, previous = 0;
        bool closing = false, paused = false, final_callout = false;
        bool focused = false, capture = false;
        enum { NoPrompt, Waiting, Fading, Weapons } tutorial = NoPrompt;
        uint64_t accepted = 0;
        UiHud hud;
    };

    UiValue send(UiMovie id, const char* name, std::initializer_list<UiValue> args = {},
                 UiChannel channel = UiChannel::External);
    void record(UiMovie id, const char* event, std::initializer_list<UiValue> args = {});
    void init_hud(UiMovie id);
    void refresh_health(UiMovie id);
    void advance(UiMovie id);

    Receiver receiver_;
    std::map<UiMovie, Movie> movies_;
    std::vector<UiMovie> layers_;
    std::vector<UiMovie> focus_;
    std::vector<UiMovie> tick_ids_;
    CacheHash events_;
    uint64_t tick_ = 0, event_count_ = 0;
};

} // namespace amr
