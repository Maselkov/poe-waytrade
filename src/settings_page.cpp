#include "settings_page.h"
#include "game.h"
#include "layer.h"
#include "wl_input.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

const char* const kHotkeyKeys[SettingsPage::kActions] = {
    "hotkey.quick",
    "hotkey.locked",
    "hotkey.map_alias",
    "hotkey.settings",
    "hotkey.displays",
    "hotkey.wiki",
};

int index(SettingsPage::Action a) { return (int)a; }

constexpr int kEffectMax = 999;  // the daemon's limit too

// "10,5,2,3": flat, per Thread, per modifier, Threads (mapcheck.rs: ModEffect).
SettingsPage::MapEffect parse_effect(const std::string& value, SettingsPage::MapEffect e) {
    int n[4];
    if (sscanf(value.c_str(), "%d,%d,%d,%d", &n[0], &n[1], &n[2], &n[3]) != 4) return e;
    for (int i = 0; i < 3; i++) e.fields[i] = std::clamp(n[i], 0, kEffectMax);
    e.threads = std::clamp(n[3], 0, 3);
    return e;
}

// Digits only, so the keyboard layout doesn't matter: the top row and the
// keypad.
char digit(uint32_t code) {
    switch (code) {
    case KEY_1: case KEY_KP1: return '1';
    case KEY_2: case KEY_KP2: return '2';
    case KEY_3: case KEY_KP3: return '3';
    case KEY_4: case KEY_KP4: return '4';
    case KEY_5: case KEY_KP5: return '5';
    case KEY_6: case KEY_KP6: return '6';
    case KEY_7: case KEY_KP7: return '7';
    case KEY_8: case KEY_KP8: return '8';
    case KEY_9: case KEY_KP9: return '9';
    case KEY_0: case KEY_KP0: return '0';
    default: return 0;
    }
}

std::string scale_text(double scale) {
    char buf[16];
    snprintf(buf, sizeof buf, "%.2f", scale);
    return buf;
}

}  // namespace

// The daemon has the same defaults (settings.rs: Hotkeys::default).
std::array<KeyCombo, SettingsPage::kActions> SettingsPage::Values::defaults() {
    // PoE2 can move with WASD, and the game sees every key we see: Ctrl+D
    // would walk the character away from the stash. The key under Esc
    // isn't bound there. No map check alias or item displays in PoE2. The
    // wiki is Ctrl+Shift+` there: W walks with WASD, and Ctrl+W is a skill.
    if (is_poe2())
        return {KeyCombo{kModCtrl, KEY_GRAVE}, KeyCombo{kModCtrl | kModAlt, KEY_GRAVE}, KeyCombo{},
                KeyCombo{kModCtrl | kModAlt, KEY_S}, KeyCombo{}, KeyCombo{kModCtrl | kModShift, KEY_GRAVE}};
    return {KeyCombo{kModCtrl, KEY_D},           KeyCombo{kModCtrl | kModAlt, KEY_D}, KeyCombo{kModAlt, KEY_D},
            KeyCombo{kModCtrl | kModAlt, KEY_S}, KeyCombo{kModCtrl | kModAlt, KEY_F}, KeyCombo{kModCtrl, KEY_W}};
}

bool SettingsPage::shown(Action action) {
    return !is_poe2() || (action != Action::MapAlias && action != Action::Displays);
}

const char* SettingsPage::action_label(Action action) {
    switch (action) {
    case Action::Quick: return "Quick look";
    case Action::Locked: return "Locked panel";
    case Action::MapAlias: return "Locked panel, again";
    case Action::Settings: return "Open settings";
    case Action::Displays: return "Price displays";
    case Action::Wiki: return "Open on wiki";
    }
    return "";
}

SettingsPage::SettingsPage() {
    scale_from_env_ = getenv("POE_WAYTRADE_UI_SCALE") != nullptr;
    send("SETTINGS\n");
    // POE_WAYTRADE_DEMO_SETTINGS=<tab 0-4>: open on start, for design work.
    if (const char* tab = getenv("POE_WAYTRADE_DEMO_SETTINGS")) {
        tab_ = (Tab)std::clamp(atoi(tab), 0, 4);
        visible_ = true;
    }
}

void SettingsPage::send(const std::string& body) { outbox_.push_back(body); }

void SettingsPage::update(WaylandInput& input, int game_clicks) {
    PriceReply reply;
    if (client_.poll(&reply)) {
        if (reply.status == "ok") {
            apply_reply(reply);
            // A change is saved once its reply is in.
            if (in_flight_.rfind("SET\n", 0) == 0 && outbox_.empty() && !note_error_ && note_.empty()) set_note("Saved");
            if (in_flight_.rfind("MAPRESET\n", 0) == 0) set_note("Profile's marks are back to the defaults");
        } else if (in_flight_.rfind("SET\n", 0) == 0 || in_flight_.rfind("MAP", 0) == 0) {
            set_note(reply.message.empty() ? "Couldn't save: " + reply.status : reply.message, true);
            // Show what the daemon has, not what we hoped.
            if (outbox_.empty()) send("SETTINGS\n");
        } else if (!loaded_) {
            poe_log("settings: %s", reply.message.c_str());
        }
        in_flight_.clear();
    }
    if (!client_.busy() && in_flight_.empty() && !outbox_.empty()) {
        in_flight_ = outbox_.front();
        outbox_.pop_front();
        client_.send_raw(in_flight_);
    }

    grab_.poll();
    handle_effect_keys();

    if (bindings_dirty_) {
        input.set_bindings(bindings());
        bindings_dirty_ = false;
    }
    if (cancel_requested_) {
        input.cancel_capture();
        cancel_requested_ = false;
    }
    if (capture_requested_) {
        input.begin_capture();
        capture_requested_ = false;
    }
    if (capturing_ && !input.capturing()) {
        if (std::optional<KeyCombo> combo = input.take_captured()) {
            Action action = *capturing_;
            capturing_.reset();
            if (combo->code == KEY_ESC && combo->mods == 0) {
                set_note("");
            } else if (combo->code == KEY_C && (combo->mods & kModCtrl)) {
                set_note("Ctrl + C copies items for the price check: press another", true);
                begin_capture(action);
            } else if (!(combo->mods & (kModCtrl | kModAlt | kModSuper))) {
                warning_ = Warning{action, *combo};
            } else {
                assign(action, *combo);
            }
            changed();
        }
    }
    // A click in the game closes the page, like a locked panel. Not while
    // recording a key: that click is how you'd notice it went to the game.
    if (visible_ && game_clicks > 0 && !capturing_) close();
}

void SettingsPage::apply_reply(const PriceReply& reply) {
    Values v = values_;
    for (const auto& [key, value] : reply.settings) {
        if (key == "league") v.league = value;
        else if (key == "status") v.status = value;
        else if (key == "min_percent") v.min_percent = atoi(value.c_str());
        else if (key == "ui_scale") v.ui_scale = atof(value.c_str());
        else if (key == "stash_scroll") v.stash_scroll = value != "off";
        else if (key == "cursor") v.desktop_cursor = value == "desktop";
        else if (key == "auto_watch") v.auto_watch = value != "off";
        else if (key == "tracking") v.gpu_tracking = value != "cpu";
        else if (key == "heist_watch") v.heist_watch = value != "off";
        else if (key == "startup_notice") v.startup_notice = value != "off";
        else if (key == "copy_check") v.copy_check = value == "on";
        else if (key == "compact_graph") v.compact_graph = value == "on";
        for (int p = 0; p < 3; p++)
            if (key == "map_effect." + std::to_string(p + 1)) v.map_effects[p] = parse_effect(value, v.map_effects[p]);
        for (int i = 0; i < kActions; i++)
            if (key == kHotkeyKeys[i]) v.hotkeys[i] = parse_combo(value);
    }
    if (reply.settings.empty()) return;  // not a settings reply
    if (v.hotkeys != values_.hotkeys) bindings_dirty_ = true;
    values_ = v;
    leagues_ = reply.league_options;
    league_current_ = reply.league_current;
    league_pinned_ = reply.league_pinned;
    league_active_ = reply.league;
    daemon_version_ = reply.version;
    daemon_log_ = reply.log;
    map_profile_ = reply.profile;
    if (!loaded_) poe_log("settings: loaded from the daemon");
    loaded_ = true;
    changed();
}

std::vector<HotkeyBinding> SettingsPage::bindings() const {
    const Hotkey hotkeys[kActions] = {Hotkey::PriceCheck, Hotkey::PriceCheckLocked, Hotkey::MapCheck,
                                      Hotkey::Settings, Hotkey::Displays,         Hotkey::Wiki};
    std::vector<HotkeyBinding> out;
    for (int i = 0; i < kActions; i++)
        if (shown((Action)i) && !values_.hotkeys[i].empty()) out.push_back({values_.hotkeys[i], hotkeys[i]});
    return out;
}

void SettingsPage::set_note(std::string note, bool error) {
    note_ = std::move(note);
    note_error_ = error;
    changed();
}

void SettingsPage::open() {
    if (visible_) return;
    visible_ = true;
    if (outbox_.empty() && in_flight_.empty()) send("SETTINGS\n");  // the league list may be new
    set_note("");
    changed();
}

void SettingsPage::close() {
    if (!visible_) return;
    visible_ = false;
    end_effect_edit(true);
    cancel_capture();
    warning_.reset();
    reset_armed_ = false;
    changed();
}

void SettingsPage::set_tab(Tab tab) {
    end_effect_edit(true);
    cancel_capture();
    warning_.reset();
    reset_armed_ = false;
    tab_ = tab;
    set_note("");
}

// ---- hotkeys ----------------------------------------------------------------

void SettingsPage::begin_capture(Action action) {
    warning_.reset();
    poe_log("settings: press the new keys for %s", action_label(action));
    capturing_ = action;
    capture_requested_ = true;
    changed();
}

void SettingsPage::cancel_capture() {
    if (!capturing_) return;
    capturing_.reset();
    capture_requested_ = false;
    cancel_requested_ = true;
    changed();
}

void SettingsPage::warning_retry() {
    if (warning_) begin_capture(warning_->action);
}

void SettingsPage::warning_accept() {
    if (!warning_) return;
    Warning w = *warning_;
    warning_.reset();
    assign(w.action, w.combo);
}

void SettingsPage::warning_keep() {
    warning_.reset();
    changed();
}

// A combination another action has moves that action to this one's old
// combination: the two swap, and the note says so.
void SettingsPage::assign(Action action, KeyCombo combo) {
    int i = index(action);
    KeyCombo old = values_.hotkeys[i];
    if (old == combo) {
        set_note("");
        return;
    }
    std::string body = "SET\n" + std::string(kHotkeyKeys[i]) + "\t" + format_combo(combo);
    std::string note;
    for (int j = 0; j < kActions; j++) {
        if (j == i || values_.hotkeys[j] != combo) continue;
        // Only some actions may be left without a key.
        KeyCombo moved = old;
        if (moved.empty() && !can_be_off((Action)j)) continue;
        values_.hotkeys[j] = moved;
        body += "\n" + std::string(kHotkeyKeys[j]) + "\t" + format_combo(moved);
        note = std::string(action_label((Action)j)) + (moved.empty() ? " is off now" : " moved to " + combo_label(moved));
    }
    values_.hotkeys[i] = combo;
    bindings_dirty_ = true;
    send(body);
    set_note(note);
}

void SettingsPage::clear_hotkey(Action action) {
    if (!can_be_off(action)) return;
    cancel_capture();
    values_.hotkeys[index(action)] = {};
    bindings_dirty_ = true;
    set(kHotkeyKeys[index(action)], "");
    set_note("");
}

void SettingsPage::set_stash_scroll(bool on) {
    if (on == values_.stash_scroll) return;
    values_.stash_scroll = on;
    set("stash_scroll", on ? "on" : "off");
    set_note("");
}

// ---- general -----------------------------------------------------------------

void SettingsPage::step_scale(int delta) {
    double scale = std::clamp(std::round(values_.ui_scale * 10 + delta) / 10, 0.5, 2.0);
    if (std::abs(scale - values_.ui_scale) < 1e-6) return;
    values_.ui_scale = scale;
    set("ui_scale", scale_text(scale));
    set_note("");
}

void SettingsPage::set_auto_watch(bool on) {
    if (on == values_.auto_watch) return;
    values_.auto_watch = on;
    set("auto_watch", on ? "on" : "off");
    set_note("");
}

void SettingsPage::set_heist_watch(bool on) {
    if (on == values_.heist_watch) return;
    values_.heist_watch = on;
    set("heist_watch", on ? "on" : "off");
    set_note("");
}

void SettingsPage::set_startup_notice(bool on) {
    if (on == values_.startup_notice) return;
    values_.startup_notice = on;
    set("startup_notice", on ? "on" : "off");
    set_note("");
}

void SettingsPage::set_copy_check(bool on) {
    if (on == values_.copy_check) return;
    values_.copy_check = on;
    set("copy_check", on ? "on" : "off");
    set_note("");
}

void SettingsPage::set_compact_graph(bool on) {
    if (on == values_.compact_graph) return;
    values_.compact_graph = on;
    set("compact_graph", on ? "on" : "off");
    set_note("");
}

void SettingsPage::set_gpu_tracking(bool on) {
    if (on == values_.gpu_tracking) return;
    values_.gpu_tracking = on;
    set("tracking", on ? "gpu" : "cpu");
    set_note("");
}

void SettingsPage::set_desktop_cursor(bool on) {
    if (on == values_.desktop_cursor) return;
    values_.desktop_cursor = on;
    set("cursor", on ? "desktop" : "game");
    set_note("");
}

// ---- price check -------------------------------------------------------------

std::vector<SettingsPage::LeagueChoice> SettingsPage::league_choices() const {
    std::vector<LeagueChoice> out = {{"auto", "Current", ""}, {"auto-hardcore", "Current hardcore", ""}};
    for (auto& c : out)
        for (const auto& [setting, league] : league_current_)
            if (setting == c.value) c.now = league;
    // A challenge league a "Current" button picks now would only be that
    // button again (and stays put when the league ends). Standard and
    // Hardcore stay: they're what "Current" picks between leagues, and
    // worth pinning. So does the saved league, so it shows as picked.
    auto doubled = [&](const std::string& name) {
        if (name == "Standard" || name == "Hardcore" || name == values_.league) return false;
        return std::any_of(league_current_.begin(), league_current_.end(),
                           [&](const auto& current) { return current.second == name; });
    };
    for (const auto& name : leagues_)
        if (!doubled(name)) out.push_back({name, name, ""});
    auto saved = [&](const LeagueChoice& c) { return c.value == values_.league; };
    if (std::none_of(out.begin(), out.end(), saved)) out.push_back({values_.league, values_.league, ""});
    return out;
}

void SettingsPage::set_league(const std::string& league) {
    if (!league_pinned_.empty() || league == values_.league) return;
    values_.league = league;
    set("league", league);
    set_note("");
}

void SettingsPage::set_status(const std::string& status) {
    if (status == values_.status) return;
    values_.status = status;
    set("status", status);
    set_note("");
}

void SettingsPage::step_min(int delta) {
    int min = std::clamp(values_.min_percent + delta, 50, 100);
    if (min == values_.min_percent) return;
    values_.min_percent = min;
    set("min_percent", std::to_string(min));
    set_note("");
}

// ---- map check ---------------------------------------------------------------

void SettingsPage::set_map_profile(int profile) {
    if (profile < 1 || profile > 3 || profile == map_profile_) return;
    end_effect_edit(true);  // into the profile it was typed for
    map_profile_ = profile;
    reset_armed_ = false;
    send("MAPPROFILE\n" + std::to_string(profile));
    set_note("");
}

const char* SettingsPage::effect_label(int field) {
    switch (field) {
    case Flat: return "%";
    case PerThread: return "% per Thread";
    case PerMod: return "% per modifier";
    }
    return "";
}

void SettingsPage::send_effect() {
    const MapEffect& e = active_effect();
    char buf[64];
    snprintf(buf, sizeof buf, "%d,%d,%d,%d", e.fields[0], e.fields[1], e.fields[2], e.threads);
    set("map_effect." + std::to_string(std::clamp(map_profile_, 1, 3)), buf);
    set_note("");
}

void SettingsPage::pick_map_threads(int n) {
    if (n < 1 || n > 3) return;
    MapEffect& e = active_effect();
    e.threads = n == e.threads ? n - 1 : n;
    send_effect();
}

void SettingsPage::set_effect(int field, int value) {
    if (field < 0 || field >= kEffectFields) return;
    value = std::clamp(value, 0, kEffectMax);
    MapEffect& e = active_effect();
    if (value == e.fields[field]) return;
    e.fields[field] = value;
    send_effect();
}

void SettingsPage::step_effect(int field, int delta) {
    if (field < 0 || field >= kEffectFields || delta == 0) return;
    if (editing_ == field) end_effect_edit(true);
    set_effect(field, active_effect().fields[field] + delta);
}

void SettingsPage::edit_effect(int field) {
    if (field < 0 || field >= kEffectFields || editing_ == field) return;
    if (!grab_.supported()) {
        set_note("Typing needs a compositor with layer-shell (KDE Plasma, Sway, Hyprland). Use the mouse wheel.");
        return;
    }
    // From one field to another keeps what was typed, and the keyboard.
    if (editing_) {
        int old = *editing_;
        if (!edit_fresh_ && !edit_text_.empty()) set_effect(old, atoi(edit_text_.c_str()));
    } else {
        grab_.take();
    }
    editing_ = field;
    edit_text_ = std::to_string(active_effect().fields[field]);
    edit_fresh_ = true;
    reset_armed_ = false;
    set_note("");
}

void SettingsPage::end_effect_edit(bool apply) {
    if (!editing_) return;
    int field = *editing_;
    editing_.reset();
    grab_.release();
    // An emptied field is 0.
    if (apply && !edit_fresh_) set_effect(field, atoi(edit_text_.c_str()));
    changed();
}

void SettingsPage::handle_effect_keys() {
    std::vector<KeyboardGrab::Key> keys = grab_.take_keys();
    if (!editing_ || keys.empty()) return;
    for (const KeyboardGrab::Key& k : keys) {
        if (char c = digit(k.code)) {
            if (edit_fresh_ || edit_text_ == "0") edit_text_.clear();
            edit_fresh_ = false;
            if (edit_text_.size() < 3) edit_text_ += c;
        } else if (k.code == KEY_BACKSPACE) {
            if (edit_fresh_) edit_text_.clear();
            else if (!edit_text_.empty()) edit_text_.pop_back();
            edit_fresh_ = false;
        } else if (k.code == KEY_DELETE) {
            edit_text_.clear();
            edit_fresh_ = false;
        } else if (k.code == KEY_TAB) {
            int next = (*editing_ + (k.shift ? kEffectFields - 1 : 1)) % kEffectFields;
            edit_effect(next);
        } else if (k.code == KEY_ENTER || k.code == KEY_KPENTER) {
            end_effect_edit(true);
            return;
        } else if (k.code == KEY_ESC) {
            end_effect_edit(false);
            return;
        }
    }
    changed();
}

void SettingsPage::reset_map_marks() {
    if (!reset_armed_) {
        reset_armed_ = true;
        changed();
        return;
    }
    reset_armed_ = false;
    send("MAPRESET\n" + std::to_string(map_profile_));
    set_note("");
}

void SettingsPage::reset_defaults() {
    cancel_capture();
    warning_.reset();
    Values defaults;
    // The map check's atlas numbers are on the Map tab: the reset keeps
    // them (so does the daemon's).
    defaults.map_effects = values_.map_effects;
    if (defaults.hotkeys != values_.hotkeys) bindings_dirty_ = true;
    values_ = defaults;
    send("SET\nreset");
    set_note("");
}
