#include "map_roller.h"
#include "hotkeys.h"
#include "layer.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {

// Ctrl+F takes the game a frame or two to focus the search; these leave it
// time, a keypress at a time.
constexpr auto kKeyGap = std::chrono::milliseconds(40);
// How long a paste waits for the keyboard to be the game's again (after
// typing into the panel) and for modifiers to be let go of.
constexpr auto kWaitForGame = std::chrono::milliseconds(1500);
// How long the clipboard save may take before pasting anyway (it's then
// not put back).
constexpr auto kSaveWait = std::chrono::milliseconds(150);
// The game reads the clipboard right away on Ctrl+V; after this the
// user's clipboard goes back regardless.
constexpr auto kPasteWait = std::chrono::milliseconds(1000);

// "a1:70,r0:50,p0:20": letter, ticked and minimum per property
// (maproll.rs: RollSettings).
bool parse_wants(const std::string& value, std::array<MapRoller::Want, MapRoller::kWants>& out) {
    char letters[3];
    int on[3], min[3];
    if (sscanf(value.c_str(), "%c%d:%d,%c%d:%d,%c%d:%d", &letters[0], &on[0], &min[0], &letters[1], &on[1], &min[1],
               &letters[2], &on[2], &min[2]) != 9)
        return false;
    for (int i = 0; i < MapRoller::kWants; i++) out[i] = {on[i] != 0, std::clamp(min[i], 0, MapRoller::kMax)};
    return true;
}

std::string format_wants(const std::array<MapRoller::Want, MapRoller::kWants>& wants) {
    const char letters[] = {'a', 'r', 'p'};
    std::string out;
    for (int i = 0; i < MapRoller::kWants; i++) {
        if (i) out += ',';
        out += letters[i];
        out += wants[i].on ? '1' : '0';
        out += ':' + std::to_string(wants[i].min);
    }
    return out;
}

}  // namespace

const char* MapRoller::want_label(int i) {
    switch (i) {
    case 0: return "Atlas Drops";
    case 1: return "Item Rarity";
    case 2: return "Pack Size";
    }
    return "";
}

void MapRoller::set_note(std::string note, bool error) {
    note_ = std::move(note);
    note_error_ = error;
    changed();
}

// A newer request for the same profile replaces one still waiting: only
// the last state matters.
void MapRoller::send(const std::string& body) {
    if (!outbox_.empty() && outbox_.back().rfind("MAPROLL\n", 0) == 0) outbox_.pop_back();
    outbox_.push_back(body);
}

void MapRoller::send_wants() {
    send("MAPROLL\n" + std::to_string(profile_) + "\t" + format_wants(wants_));
    changed();
}

MapRoller::MapRoller() {
    // POE_WAYTRADE_DEMO_ROLLER=1: open on start, for design work; =copy
    // also presses Copy (tests/clipboard-kwin.sh roller).
    if (const char* demo = getenv("POE_WAYTRADE_DEMO_ROLLER")) {
        open();
        // Ready's search, which has a minimum to check for too.
        copy_wanted_ = std::string(demo) == "copy";
        if (copy_wanted_) last_ = Search::Ready;
    }
}

void MapRoller::open() {
    if (visible_) return;
    visible_ = true;
    set_note("");
    // The daemon's active profile: the map check's, wherever it was last
    // switched.
    send("MAPROLL\n0");
    changed();
}

void MapRoller::close() {
    if (!visible_) return;
    visible_ = false;
    end_edit(true);
    changed();
}

void MapRoller::set_profile(int profile) {
    if (profile < 1 || profile > 3 || profile == profile_) return;
    end_edit(true);  // into the profile it was typed for
    profile_ = profile;
    set_note("");
    send("MAPROLL\n" + std::to_string(profile_));
    changed();
}

void MapRoller::toggle_want(int i) {
    if (i < 0 || i >= kWants) return;
    if (editing_ == i) end_edit(true);
    wants_[i].on = !wants_[i].on;
    set_note("");
    send_wants();
}

void MapRoller::set_min(int i, int value) {
    value = std::clamp(value, 0, kMax);
    if (wants_[i].min == value && wants_[i].on) return;
    wants_[i].min = value;
    wants_[i].on = true;  // a minimum you set is one you want
    send_wants();
}

void MapRoller::step_min(int i, int delta) {
    if (i < 0 || i >= kWants || delta == 0) return;
    if (editing_ == i) end_edit(true);
    set_note("");
    set_min(i, wants_[i].min + delta);
}

void MapRoller::edit_min(int i) {
    if (i < 0 || i >= kWants || editing_ == i) return;
    if (!grab_.supported()) {
        set_note("Typing needs a compositor with layer-shell (KDE Plasma, Sway, Hyprland). Use − / + or the wheel.");
        return;
    }
    // From one field to another keeps what was typed, and the keyboard.
    if (editing_) {
        if (!edit_fresh_ && !edit_text_.empty()) set_min(*editing_, atoi(edit_text_.c_str()));
    } else {
        grab_.take();
    }
    editing_ = i;
    edit_text_ = std::to_string(wants_[i].min);
    edit_fresh_ = true;
    set_note("");
    changed();
}

void MapRoller::end_edit(bool apply) {
    if (!editing_) return;
    int i = *editing_;
    editing_.reset();
    grab_.release();
    if (apply && !edit_fresh_) set_min(i, atoi(edit_text_.c_str()));
    changed();
}

void MapRoller::handle_keys() {
    std::vector<KeyboardGrab::Key> keys = grab_.take_keys();
    if (!editing_ || keys.empty()) return;
    for (const KeyboardGrab::Key& k : keys) {
        if (char c = key_digit(k.code)) {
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
            edit_min((*editing_ + (k.shift ? kWants - 1 : 1)) % kWants);
        } else if (k.code == KEY_ENTER || k.code == KEY_KPENTER) {
            end_edit(true);
            return;
        } else if (k.code == KEY_ESC) {
            end_edit(false);
            return;
        }
    }
    changed();
}

void MapRoller::apply_reply(const PriceReply& reply) {
    // A change still on its way would put back what's on screen now.
    if (outbox_.empty() && !editing_) {
        std::array<Want, kWants> wants = wants_;
        if (parse_wants(reply.roll, wants)) wants_ = wants;
        profile_ = std::clamp(reply.profile, 1, 3);
    }
    effect_ = reply.effect;
    regex_ = reply.regex;
    length_ = reply.length;
    safe_regex_ = reply.safe_regex;
    safe_length_ = reply.safe_length;
    limit_ = reply.limit;
    deadly_ = reply.deadly;
    broad_ = reply.broad;
    loaded_ = true;
    changed();
}

void MapRoller::copy() {
    end_edit(true);
    copy_wanted_ = true;
    changed();
}

void MapRoller::submit(Search search) {
    end_edit(true);
    last_ = search;
    submit_wanted_ = true;
    changed();
}

void MapRoller::update(WaylandInput& input, UinputKeyboard& keyboard, int game_clicks, Clock::time_point now) {
    PriceReply reply;
    if (client_.poll(&reply)) {
        if (reply.status == "ok") {
            apply_reply(reply);
        } else {
            set_note(reply.message.empty() ? "The daemon didn't answer: " + reply.status : reply.message, true);
            copy_wanted_ = submit_wanted_ = false;
        }
        in_flight_.clear();
    }
    if (!client_.busy() && in_flight_.empty() && !outbox_.empty()) {
        in_flight_ = outbox_.front();
        outbox_.pop_front();
        client_.send_raw(in_flight_);
    }

    grab_.poll();
    handle_keys();

    // Copy and the paste buttons, once the search matches what's on screen.
    if ((copy_wanted_ || submit_wanted_) && !pending() && loaded_) {
        const std::string& regex = this->regex(last_);
        if (regex.empty()) {
            set_note(last_ == Search::Safe ? "No deadly mods to hide: mark some in the map check"
                                           : "Tick a minimum, or mark deadly mods in the map check",
                     true);
        } else if (copy_wanted_) {
            if (input.set_clipboard_text(regex, false)) {
                set_note(last_ == Search::Safe ? "Copied Safe" : "Copied Ready");
                // POE_WAYTRADE_TEST_STALL=<ms>: hold up this frame after
                // copying, as Wine holds up the game's thread while it reads
                // a paste: the clipboard must still be served
                // (tests/clipboard-kwin.sh roller).
                if (const char* ms = getenv("POE_WAYTRADE_TEST_STALL")) {
                    poe_log("test stall: %s ms", ms);
                    std::this_thread::sleep_for(std::chrono::milliseconds(atoi(ms)));
                }
            } else {
                set_note("Couldn't set the clipboard", true);
            }
        } else if (paste_ == Paste::None) {
            paste_text_ = regex;
            paste_ = Paste::Wait;
            paste_deadline_ = now + kWaitForGame;
            close();
        }
        copy_wanted_ = submit_wanted_ = false;
    }
    run_paste(input, keyboard, now);

    // A click in the game closes the panel, like the settings page.
    if (visible_ && game_clicks > 0) close();
}

void MapRoller::run_paste(WaylandInput& input, UinputKeyboard& keyboard, Clock::time_point now) {
    if (paste_ == Paste::None || now < paste_next_) return;
    auto press = [&](uint16_t key) {
        we_pressed_ctrl_ = !input.ctrl_held();
        if (we_pressed_ctrl_) keyboard.key(KEY_LEFTCTRL, true);
        keyboard.key(key, true);
        keyboard.sync();
    };
    auto release = [&](uint16_t key) {
        keyboard.key(key, false);
        if (we_pressed_ctrl_) keyboard.key(KEY_LEFTCTRL, false);
        keyboard.sync();
    };
    switch (paste_) {
    case Paste::None: break;
    case Paste::Wait:
        // The keys go to whatever has the keyboard: wait for the game to
        // have it back (typing into the panel took it), and for the user's
        // own modifiers (Ctrl+Alt+F is another hotkey) to be let go of.
        if (!keyboard.ok()) {
            poe_log("map roller: no virtual keyboard (%s); copied instead", keyboard.error().c_str());
            input.set_clipboard_text(paste_text_, false);
            paste_ = Paste::None;
            break;
        }
        if (input.focused() && !grab_.active() && (input.mods() & ~kModCtrl) == 0) {
            input.save_selection();
            paste_ = Paste::Save;
            paste_deadline_ = now + kSaveWait;
        } else if (now > paste_deadline_) {
            poe_log("map roller: the game doesn't have the keyboard; copied the search instead");
            input.set_clipboard_text(paste_text_, false);
            paste_ = Paste::None;
        }
        break;
    case Paste::Save:
        if (!input.selection_saved() && now < paste_deadline_) break;
        if (!input.set_clipboard_text(paste_text_, input.selection_saved())) {
            poe_log("map roller: couldn't set the clipboard");
            input.forget_saved_selection();
            paste_ = Paste::None;
            break;
        }
        paste_reads_ = input.own_text_reads();
        press(KEY_F);
        paste_ = Paste::FocusDown;
        break;
    case Paste::FocusDown:
        release(KEY_F);
        paste_ = Paste::FocusUp;
        paste_next_ = now + kKeyGap;
        break;
    case Paste::FocusUp:
        press(KEY_A);
        paste_ = Paste::SelectDown;
        break;
    case Paste::SelectDown:
        release(KEY_A);
        paste_ = Paste::SelectUp;
        paste_next_ = now + kKeyGap;
        break;
    case Paste::SelectUp:
        press(KEY_V);
        paste_ = Paste::PasteDown;
        break;
    case Paste::PasteDown:
        release(KEY_V);
        paste_ = Paste::PasteUp;
        paste_deadline_ = now + kPasteWait;
        break;
    case Paste::PasteUp:
        if (input.own_text_reads() == paste_reads_ && now < paste_deadline_) break;
        poe_log("map roller: pasted %zu characters%s", paste_text_.size(),
                input.own_text_reads() == paste_reads_ ? " (the game didn't read them)" : "");
        // Back to what the user had copied, if it was saved.
        input.restore_selection();
        paste_ = Paste::None;
        break;
    }
}
