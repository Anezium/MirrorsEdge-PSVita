#include "ui_runtime.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace amr {
namespace {

struct AssetInfo { const char* name; int pages; UiEdge edge; };
constexpr AssetInfo assets[] = {
    {"", 0, UiEdge::Up}, {"HUD", 0, UiEdge::Up}, {"inGameMenu", 0, UiEdge::Up},
    {"weaponFound", 0, UiEdge::Up}, {"Dodge", 1, UiEdge::Up}, {"ShrinkSense", 2, UiEdge::Down},
    {"Vents", 3, UiEdge::Up}, {"VorpalBlade", 1, UiEdge::Up}, {"FloatCycle", 2, UiEdge::Up},
    {"PepperGrinder", 1, UiEdge::Up}, {"Snouts", 4, UiEdge::Up},
    {"ClockBombCombat", 2, UiEdge::Up}, {"BlockUmbrella", 2, UiEdge::Up},
    {"ClockBombBreakableWall", 3, UiEdge::Up}, {"AimingSwitch", 3, UiEdge::Down},
    {"Hysteria", 4, UiEdge::Up}, {"ClockBombPressurePad", 2, UiEdge::Up}
};
const AssetInfo& info(UiAsset a) { return assets[static_cast<unsigned>(a)]; }

// Frame one is tick zero. The fixed movie clock exposes floor(tick*1000/30)
// ms. Use the same integer conversion at both ends of a tween. All controller
// durations are integer multiples of 100 ms and end at an exact tick offset.
constexpr uint64_t fade_ticks = 15, page_delay = 6, exit_alpha_ticks = 30;

float progress(uint64_t elapsed, uint64_t duration) {
    return float(std::min(elapsed, duration)) / float(duration);
}

int integer(const UiValue& value, int fallback = 0) {
    if (const auto* n = std::get_if<int32_t>(&value)) return *n;
    if (const auto* n = std::get_if<float>(&value); n && *n > -2147483648.f && *n < 2147483648.f)
        return int(*n);
    return fallback;
}

bool boolean(const UiValue& value, bool fallback) {
    if (const auto* b = std::get_if<bool>(&value)) return *b;
    return integer(value, fallback) != 0;
}

void remove_id(std::vector<UiMovie>& vector, UiMovie id) {
    vector.erase(std::remove(vector.begin(), vector.end(), id), vector.end());
}

} // namespace

UiAsset ui_asset(std::string_view name) {
    if (name == "Float") name = "FloatCycle";
    for (unsigned i = 1; i < std::size(assets); ++i)
        if (name == assets[i].name) return UiAsset(i);
    return UiAsset::Unknown;
}

const char* ui_asset_name(UiAsset asset) { return info(asset).name; }

void UiRuntime::record(UiMovie id, const char* event, std::initializer_list<UiValue> args) {
    ++event_count_;
    auto scalar = [&](auto v) { events_.update(&v, sizeof v); };
    auto string = [&](std::string_view s) {
        scalar(uint32_t(s.size()));
        events_.update(s.data(), s.size());
    };
    scalar(tick_);
    scalar(id);
    string(event);
    scalar(uint8_t(args.size()));
    for (const UiValue& value : args) {
        scalar(uint8_t(value.index()));
        if (auto* b = std::get_if<bool>(&value)) scalar(uint8_t(*b));
        if (auto* n = std::get_if<int32_t>(&value)) scalar(*n);
        if (auto* n = std::get_if<float>(&value)) scalar(*n);
        if (auto* s = std::get_if<std::string>(&value)) string(*s);
    }
}

UiValue UiRuntime::send(UiMovie id, const char* name, std::initializer_list<UiValue> args,
                          UiChannel channel) {
    record(id, channel == UiChannel::Command ? "FSCommand" : "ExternalInterface");
    record(id, name, args);
    return receiver_ ? receiver_(id, channel, name, args) : UiValue{};
}

bool UiRuntime::open(UiMovie id, UiAsset asset, bool focused, bool capture, std::string_view identity) {
    if (!id || asset == UiAsset::Unknown) return false;
    if (movies_.count(id)) return true;
    Movie m;
    m.asset = asset;
    m.page = info(asset).pages ? 1 : 0;
    movies_.emplace(id, m);
    layers_.push_back(id);
    record(id, "OpenMovie", {int32_t(asset), std::string(identity)});
    if (focused || capture) focus(id, focused, capture);
    if (info(asset).pages) send(id, "PlayWeaponPickupSound");
    return true;
}

bool UiRuntime::close(UiMovie id) {
    if (!movies_.erase(id)) return false;
    remove_id(focus_, id);
    remove_id(layers_, id);
    record(id, "CloseMovie");
    return true;
}

bool UiRuntime::focus(UiMovie id, bool focused, bool capture) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    auto& m = it->second;
    if (m.focused == focused && m.capture == capture &&
        ((!focused && !capture) || (!focus_.empty() && focus_.back() == id))) return true;
    m.focused = focused;
    m.capture = capture;
    remove_id(focus_, id);
    if (focused || capture) focus_.push_back(id);
    if (!focused && !capture && m.asset == UiAsset::Journal) { m.page = 0; m.closing = false; }
    record(id, "SetFocus", {focused, capture});
    return true;
}

bool UiRuntime::pause(UiMovie id, bool paused) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    if (it->second.paused != paused) record(id, "PauseMovie", {paused});
    it->second.paused = paused;
    return true;
}

bool UiRuntime::invoke(UiMovie id, std::string_view method, const UiValue& arg,
                       const UiValue& second) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    Movie& m = it->second;
    if (method.substr(0, 6) == "_root.") method.remove_prefix(6);
    if (m.asset == UiAsset::WeaponFound && method == "found" && !m.closing) {
        const auto* variant = std::get_if<std::string>(&arg);
        if (!variant || variant->size() != 1 || (*variant)[0] < '1' || (*variant)[0] > '4')
            return false;
        m.page = (*variant)[0] - '0';
        m.entered = m.age;
        record(id, "found", {arg});
        send(id, "PlayWeaponPickupSound");
        return true;
    }
    if (m.asset == UiAsset::Journal && method == "openMenu") {
        m.page = 1;
        m.entered = m.age;
        record(id, "openMenu");
        return true;
    }
    if (m.asset != UiAsset::Hud) return false;
    if (method == "UpdateAliceHealth") {
        if (std::holds_alternative<std::monostate>(arg)) refresh_health(id);
        else {
            m.hud.health = integer(arg);
            m.hud.health_max = integer(second);
            record(id, "UpdateAliceHealth", {arg, second});
        }
        return true;
    }
    if (method == "UpdateTeeth") {
        int teeth = integer(arg, -1);
        if (teeth < 0) teeth = query_int(id, "getTeethNumber");
        auto current = movies_.find(id);
        if (current == movies_.end()) return false;
        current->second.hud.teeth = teeth;
        record(id, "UpdateTeeth", {int32_t(teeth)});
        return true;
    } else if (method == "changeWeapon") {
        m.hud.weapon = integer(arg, -1);
    } else if (method == "hideHUD" || method == "Hide" || method == "showHUD") {
        m.hud.visible = method == "showHUD" || (method == "Hide" && !boolean(arg, true));
    } else if (method == "ChangeAliceEnvironment") {
        m.hud.london = boolean(arg, false);
    } else if (method == "weaponUpgrade" && m.tutorial == Movie::NoPrompt) {
        m.tutorial = Movie::Waiting;
        focus(id, true, true);
    } else {
        return false;
    }
    record(id, std::string(method).c_str(), {arg});
    return true;
}

int UiRuntime::query_int(UiMovie id, const char* name) {
    return receiver_ ? integer(receiver_(id, UiChannel::External, name, {})) : 0;
}

void UiRuntime::refresh_health(UiMovie id) {
    const int health = query_int(id, "getAliceHealth");
    const int maximum = query_int(id, "getAliceHealthMax");
    auto it = movies_.find(id);
    if (it == movies_.end()) return;
    it->second.hud.health = health;
    it->second.hud.health_max = maximum;
    record(id, "UpdateAliceHealth", {int32_t(health), int32_t(maximum)});
}

UiMovie UiRuntime::focused() const {
    for (auto it = focus_.rbegin(); it != focus_.rend(); ++it)
        if (movies_.at(*it).focused) return *it;
    return 0;
}

bool UiRuntime::captures() const {
    return !focus_.empty() && movies_.at(focus_.back()).capture;
}

int UiRuntime::page(UiMovie id) const {
    const auto it = movies_.find(id);
    return it == movies_.end() ? 0 : it->second.page;
}

bool UiRuntime::listening(UiMovie id) const {
    const auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    const auto& m = it->second;
    return m.page && m.asset != UiAsset::Journal && !m.closing &&
           m.age - m.entered >= fade_ticks;
}

bool UiRuntime::key(UiEdge edge, int code) {
    const UiMovie id = focused();
    const bool captured = captures();
    if (!id) return captured;
    Movie& m = movies_.at(id);
    if (m.tutorial == Movie::Waiting && edge == UiEdge::Down && code == 13) {
        m.tutorial = Movie::Fading;
        m.accepted = m.age;
        record(id, "WeaponUpgradeAccepted");
        send(id, "pauseGame", {true});
        return true;
    }
    if (m.asset == UiAsset::Journal && m.page && !m.closing && edge == UiEdge::Up &&
        code == 27 && m.age - m.entered >= fade_ticks) {
        m.closing = true;
        m.exited = m.age;
        record(id, "JournalBack");
        return true;
    }
    const auto& spec = info(m.asset);
    if (!listening(id) || edge != spec.edge || (code != 13 && code != 27)) return captured;
    if (code == 13 && m.page < spec.pages) {
        m.previous = m.page++;
        m.page_changed = m.age;
        record(id, "Page", {int32_t(m.page)});
        send(id, "PlaySound", {std::string("SelectSound")});
    } else {
        m.closing = true;
        m.exited = m.age;
        if (spec.pages) send(id, "PlaySound", {std::string("SelectBackSound")});
        send(id, "onClose", {std::string()}, UiChannel::Command);
    }
    return true;
}

void UiRuntime::finish_weapon_tutorial(UiMovie id) {
    auto it = movies_.find(id);
    if (it == movies_.end() || it->second.tutorial != Movie::Weapons) return;
    it->second.tutorial = Movie::NoPrompt;
    send(id, "pauseGame", {false});
    send(id, "onWeaponTutorialClose", {std::string()}, UiChannel::Command);
    send(id, "finishFirstWeaponUpgrade");
    focus(id, false, false);
}

void UiRuntime::advance(UiMovie id) {
    auto it = movies_.find(id);
    if (it == movies_.end() || it->second.paused) return;
    Movie& m = it->second;
    ++m.age;
    if (m.asset == UiAsset::Journal && m.closing && m.age - m.exited == 3) {
        m.page = 0;
        m.closing = false;
        send(id, "continueGame");
        return;
    }
    if (m.closing && m.age - m.exited == fade_ticks) {
        // The script receiver can close the instance synchronously.
        send(id, "close", {true});
        close(id);
        return;
    }
    if (m.tutorial == Movie::Fading && m.age - m.accepted == fade_ticks) {
        m.tutorial = Movie::Weapons;
        record(id, "FirstUpgrade");
    }
    if (m.asset == UiAsset::Hud && m.age == 1) refresh_health(id);
}

void UiRuntime::tick() {
    ++tick_;
    tick_ids_.assign(layers_.begin(), layers_.end());
    for (UiMovie id : tick_ids_) advance(id);
}

std::vector<UiView> UiRuntime::views() const {
    std::vector<UiView> result;
    result.reserve(layers_.size());
    for (UiMovie id : layers_) {
        const Movie& m = movies_.at(id);
        if (m.asset == UiAsset::Hud) {
            if (m.hud.visible && !m.hud.london) result.push_back({m.asset, 0, 0, 1, 0, 0, 1, m.hud});
            continue;
        }
        if (!m.page) continue;
        float alpha = progress(m.age - m.entered, fade_ticks);
        float slide = 0;
        if (m.closing) {
            alpha *= 1.f - progress(m.age - m.exited, exit_alpha_ticks);
            const float p = progress(m.age - m.exited, fade_ticks);
            slide = p * p;
        }
        const float base_alpha = alpha;
        float outgoing = 0;
        if (m.previous) {
            const uint64_t elapsed = m.age - m.page_changed;
            outgoing = alpha * (1.f - progress(elapsed, fade_ticks));
            alpha *= progress(elapsed > page_delay ? elapsed - page_delay : 0, fade_ticks);
        }
        result.push_back({m.asset, m.page, m.previous, alpha, outgoing, slide, base_alpha, m.hud});
    }
    return result;
}

} // namespace amr
