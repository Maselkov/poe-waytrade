// The map roller: a panel (its own hotkey) that builds a stash search for
// rolled maps. It hides maps with the profile's deadly mods (the map check's
// marks) and keeps those with at least the wanted Atlas Drops, rarity and
// pack size. The daemon builds the regex and keeps each profile's choices
// (daemon/src/maproll.rs); we show them, send each change, and put the
// search into the game: Submit pastes it into the stash search (Ctrl+F,
// Ctrl+A, Ctrl+V, the user's clipboard put back after), Copy only copies it.
#pragma once

#include "daemon_client.h"
#include "uinput_kbd.h"
#include "wl_grab.h"
#include "wl_input.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

class MapRoller {
public:
    using Clock = std::chrono::steady_clock;

    // Atlas Drops, Item Rarity, Monster Pack Size: the daemon's order.
    static constexpr int kWants = 3;
    static constexpr int kMax = 999;  // the daemon's limit too
    struct Want {
        bool on = false;
        int min = 0;  // as the map's tooltip shows it
        bool operator==(const Want&) const = default;
    };
    static const char* want_label(int i);

    // Once per frame: daemon replies, typed digits, and a paste in progress.
    // `game_clicks`: clicks on the game, which close the panel.
    void update(WaylandInput& input, UinputKeyboard& keyboard, int game_clicks, Clock::time_point now);
    uint64_t revision() const { return revision_; }

    bool visible() const { return visible_; }
    // Opens on the map check's active profile.
    MapRoller();
    void open();
    void close();

    int profile() const { return profile_; }
    void set_profile(int profile);
    const std::array<Want, kWants>& wants() const { return wants_; }
    void toggle_want(int i);
    void step_min(int i, int delta);  // the −/+ buttons and the wheel
    // A click types into the minimum, taking the keyboard where the
    // compositor lets us (wl_grab.h): digits, Backspace, Tab, Enter, Esc.
    void edit_min(int i);
    std::optional<int> editing() const { return editing_; }
    const std::string& edit_text() const { return edit_text_; }
    bool typing() const { return grab_.active(); }

    // From the daemon's last reply.
    bool loaded() const { return loaded_; }
    // Out of date: a change hasn't been answered yet.
    bool pending() const { return client_.busy() || !outbox_.empty(); }
    int effect() const { return effect_; }  // the atlas tree's % on a 6-mod map
    const std::string& regex() const { return regex_; }
    int length() const { return length_; }
    int limit() const { return limit_; }
    int deadly() const { return deadly_; }
    const std::vector<std::string>& broad() const { return broad_; }

    // Copy: the search on the clipboard. Submit: closes the panel and
    // pastes it into the stash search (or the map device's), keeping the
    // user's clipboard.
    void copy();
    void submit();
    const std::string& note() const { return note_; }
    bool note_error() const { return note_error_; }

private:
    void changed() { revision_++; }
    void set_note(std::string note, bool error = false);
    void send(const std::string& body);
    void send_wants();
    void apply_reply(const PriceReply& reply);
    void set_min(int i, int value);
    void end_edit(bool apply);
    void handle_keys();
    void run_paste(WaylandInput& input, UinputKeyboard& keyboard, Clock::time_point now);

    uint64_t revision_ = 0;
    bool visible_ = false;
    int profile_ = 1;
    std::array<Want, kWants> wants_ = {Want{true, 70}, Want{false, 50}, Want{false, 20}};
    bool loaded_ = false;
    int effect_ = 0;
    std::string regex_;
    int length_ = 0, limit_ = 250, deadly_ = 0;
    std::vector<std::string> broad_;
    std::string note_;
    bool note_error_ = false;

    KeyboardGrab grab_;
    std::optional<int> editing_;
    std::string edit_text_;
    bool edit_fresh_ = false;  // the first digit replaces the value

    // Copy and Submit wait for the daemon to answer the last change, so they
    // use the search that goes with what's on screen.
    bool copy_wanted_ = false;
    bool submit_wanted_ = false;
    // Submit's paste, a step per frame or so: wait for the keyboard to be
    // the game's again, save the clipboard, put the search on it, then
    // Ctrl+F (focus the search), Ctrl+A (select what's there), Ctrl+V, and
    // put the clipboard back once the game has read it.
    enum class Paste { None, Wait, Save, FocusDown, FocusUp, SelectDown, SelectUp, PasteDown, PasteUp };
    Paste paste_ = Paste::None;
    Clock::time_point paste_next_{}, paste_deadline_{};
    std::string paste_text_;
    uint64_t paste_reads_ = 0;  // the clipboard's reads of our text before the paste
    bool we_pressed_ctrl_ = false;

    // Requests go out one at a time, in order.
    DaemonClient client_;
    std::deque<std::string> outbox_;
    std::string in_flight_;
};
