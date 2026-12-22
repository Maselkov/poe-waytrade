#include "price_check.h"
#include "game.h"
#include "icons.h"
#include "layer.h"
#include "wl_input.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cstring>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace {

// PoE copies the item within a frame or two; this is generous.
constexpr auto kCopyTimeout = std::chrono::milliseconds(1000);
// How long Ctrl+D waits for the clipboard to be saved before copying anyway
// (the save can still finish, and the restore waits for it). Text arrives in
// a few ms; big images take longer.
constexpr auto kClipboardSaveWait = std::chrono::milliseconds(150);
// A quick panel closes once the mouse is this far (logical px) from where
// the hotkey was pressed, unless Ctrl is held.
constexpr float kQuickCloseDistance = 40.0f;
// A pinned panel closes once the pointer has been off it this long.
constexpr auto kPinnedLeaveGrace = std::chrono::milliseconds(250);
// A click on the listings' currency searches this long after the last one.
constexpr auto kCurrencyDelay = std::chrono::milliseconds(600);

// The item text with a name line, as the game copies an identified unique:
// an unidentified one whose art matched is then checked (and searched) by
// name.
std::string with_name(const std::string& text, const std::string& name) {
    size_t at = text.find("Rarity: ");
    size_t eol = at == std::string::npos ? at : text.find('\n', at);
    if (eol == std::string::npos) return text;
    const char* end = eol > 0 && text[eol - 1] == '\r' ? "\r\n" : "\n";
    return text.substr(0, eol + 1) + name + end + text.substr(eol + 1);
}

// Ctrl+D on a map opens the map check (is it safe to run?); logbooks are
// mostly about what they're worth, and a white map or invitation has no mods
// to check.
PriceCheck::Purpose default_purpose(const ParsedItem& item) {
    if (!is_map_like(item) || item.item_class == "Expedition Logbooks" || item.rarity == "Normal")
        return PriceCheck::Purpose::Price;
    return PriceCheck::Purpose::Map;
}

}  // namespace

PriceCheck::PriceCheck() {
    wake_.ping();
    test_copy_ = getenv("POE_WAYTRADE_TEST_COPY") != nullptr;
    // For working on the UI without the game: open the panel on start with
    // an item as if it had just been copied.
    if (const char* path = getenv("POE_WAYTRADE_DEMO_ITEM")) {
        std::ifstream f(path);
        item_text_.assign(std::istreambuf_iterator<char>(f), {});
        item_ = parse_item_text(item_text_);
        status_ = item_ ? "" : std::string("POE_WAYTRADE_DEMO_ITEM isn't PoE item text: ") + path;
        pending_purpose_ = item_ ? default_purpose(*item_) : Purpose::Price;
        // POE_WAYTRADE_DEMO_VIEW=price: a map opens on its price instead.
        const char* view = getenv("POE_WAYTRADE_DEMO_VIEW");
        if (view && std::string(view) == "price") pending_purpose_ = Purpose::Price;
        // POE_WAYTRADE_DEMO_PRESET=base: open on the "Base item" preset.
        const char* preset = getenv("POE_WAYTRADE_DEMO_PRESET");
        if (item_ && preset) daemon_.request_prepare(preset, item_text_);
        else if (item_) pending_purpose_ == Purpose::Map ? daemon_.request_map(item_text_) : daemon_.request(item_text_);
        pending_mode_ = Mode::Locked;
        demo_ = true;
        if (const char* n = getenv("POE_WAYTRADE_DEMO_RANGE")) demo_range_clicks_ = atoi(n);
        open();
    }
    // POE_WAYTRADE_DEMO_RUNESHAPE=<file.ppm>: a PoE2 frame (binary PPM) with
    // the Runeshape panel open: its rewards' column is read and priced as a
    // check would, and the tags go where they would on that frame.
    if (const char* path = getenv("POE_WAYTRADE_DEMO_RUNESHAPE"); path && !demo_) {
        std::ifstream f(path, std::ios::binary);
        std::string magic;
        int w = 0, h = 0, max = 0;
        f >> magic >> w >> h >> max;
        f.get();  // the one whitespace before the pixels
        std::vector<uint8_t> frame((size_t)std::max(w, 0) * std::max(h, 0) * 3);
        f.read((char*)frame.data(), (std::streamsize)frame.size());
        int x0 = (int)(kRuneTextLeft * h), y0 = (int)(kRunePanelTop * h);
        int cw = std::min(w, (int)(kRuneTextRight * h)) - x0, ch = (int)(kRunePanelBottom * h) - y0;
        if (magic == "P6" && max == 255 && f && cw > 0 && ch > 0) {
            std::vector<uint8_t> column;
            for (int y = y0; y < y0 + ch; y++)
                column.insert(column.end(), frame.begin() + ((size_t)y * w + x0) * 3,
                              frame.begin() + ((size_t)y * w + x0 + cw) * 3);
            runeshape_client_.send_raw("RUNESHAPE\n" + std::to_string(cw) + " " + std::to_string(ch) + "\n" +
                                       base64_encode(column.data(), column.size()));
            runeshape_x_ = (float)x0;
            runeshape_y_ = (float)y0;
            runeshape_frame_height_ = h;
            runeshape_awaited_ = true;
            runeshape_awaited_at_ = Clock::now();
        } else {
            status_ = std::string("POE_WAYTRADE_DEMO_RUNESHAPE isn't a binary PPM frame: ") + path;
            open();
        }
        pending_mode_ = Mode::Locked;
        demo_ = true;
    }
}

bool PriceCheck::anchor(float* x, float* y) const {
    if (!has_anchor_) return false;
    *x = anchor_x_;
    *y = anchor_y_;
    return true;
}

void PriceCheck::update(WaylandInput& input, Clock::time_point now, int frame_height) {
    if (release_pending_) {
        keyboard_.key(KEY_C, false);
        if (we_pressed_alt_) keyboard_.key(KEY_LEFTALT, false);
        if (we_pressed_ctrl_) keyboard_.key(KEY_LEFTCTRL, false);
        keyboard_.sync();
        release_pending_ = false;
    }

    if (test_copy_ && !test_copy_at_) test_copy_at_ = now + std::chrono::seconds(2);
    if (test_copy_ && test_copy_at_ && now > *test_copy_at_ && input.focused()) {
        test_copy_at_ = Clock::time_point::max();
        poe_log("test copy: Ctrl+D");
        request_copy(input, Mode::Locked, Purpose::Price);
    }

    for (Hotkey key : input.take_hotkeys()) {
        switch (key) {
        case Hotkey::PriceCheck:
            request_copy(input, Mode::Quick, Purpose::Price);
            break;
        case Hotkey::PriceCheckLocked:
            request_copy(input, Mode::Locked, Purpose::Price);
            break;
        case Hotkey::Displays:
            displays_toggles_++;
            break;
        case Hotkey::Wiki:
            request_copy(input, Mode::Locked, Purpose::Wiki);
            break;
        case Hotkey::MapRoll:
            // Pressed again with the panel open: the last search again,
            // for checking the stash after each batch of currency.
            if (roller_.visible())
                roller_.repeat();
            else
                roller_.open();
            break;
        case Hotkey::Settings:
            if (settings_.visible())
                settings_.close();
            else
                open_settings();
            break;
        case Hotkey::CopySeen:
            // The echo of ours (then we're already waiting and keep the
            // hotkey's mode), or the user's own Ctrl+C on an item, which
            // opens a quick look if the setting's on.
            if (waiting_)
                deadline_ = now + kCopyTimeout;
            else if (settings_.values().copy_check)
                begin_wait(input, Mode::Quick, Purpose::Price, now + kCopyTimeout);
            break;
        }
    }

    if (copy_queued_ && (input.selection_saved() || now > copy_queued_until_)) send_copy_keys(input);
    // Not while typing into a panel: the keyboard isn't the game's then.
    bool typing = grab_.active() || settings_.typing() || roller_.typing();
    stash_scroll_.update(input, keyboard_, frame_height, settings_.values().stash_scroll && !typing);
    if (waiting_) wait_for_clipboard(input, now);
    int game_clicks = input.take_game_clicks();
    apply_closing_rules(input, game_clicks, now);
    settings_.update(input, game_clicks);
    roller_.update(input, keyboard_, game_clicks, now);
    grab_.poll();
    if (grab_.focused() != grab_focused_) {
        grab_focused_ = grab_.focused();
        changed();  // the hint says whether keys reach us yet
    }
    handle_edit_keys();
    // Typing ends with the panel, or with a click in the game.
    if (edit_ && !visible_) end_edit(false);

    PriceReply reply;
    if (daemon_.poll(&reply)) {
        // A failed re-search (e.g. rate limited) keeps the filters on screen.
        if (reply.status == "error" && reply_ && reply_->status == "trade") {
            status_ = reply.message;
        } else {
            if (edit_) end_edit(false);
            // The same item's other preset: its listings' currency stays, as
            // the daemon may not keep it (cycle_currency).
            if (reply_ && reply_->status == "trade" && reply.status == "trade" && !reply.searched)
                reply.currency = reply_->currency;
            reply_ = std::move(reply);
            stale_ = false;
            request_icons();
            // POE_WAYTRADE_DEMO_SEARCH=1: a demo item searches by itself, so
            // the searched state can be checked without clicking.
            if (demo_ && reply_->status == "trade" && !reply_->searched && getenv("POE_WAYTRADE_DEMO_SEARCH")) search();
            // POE_WAYTRADE_DEMO_EDIT=<filter index>[:max]: a demo item starts
            // typing into that filter's minimum (or maximum), as if it were
            // clicked.
            if (const char* e = getenv("POE_WAYTRADE_DEMO_EDIT"); demo_ && e && reply_->status == "trade" && !reply_->searched)
                edit_bounds(atoi(e), strstr(e, ":max") ? 1 : 0);
        }
        changed();
    }
    if (wake_.poll(&reply)) {
        daemon_state_ = reply.status == "ready" || reply.status == "loading" ? reply.status : "error";
        daemon_error_ = reply.message;
        if (daemon_state_ == "error") poe_log("daemon wake-up: %s", reply.message.c_str());
        changed();
    }
    // While prices load (the start-up notice says so), ask again now and
    // then, so it can say when they're in.
    if (daemon_state_ == "loading" && !wake_.busy() && now - wake_at_ > std::chrono::seconds(1)) {
        wake_at_ = now;
        wake_.ping();
    }
    match_art();
    if (art_client_.poll(&reply)) {
        // Only for the check it was sent for, and only to narrow its list.
        if (art_check_ == check_id_ && reply.status == "ok" && !reply.matched.empty() && reply_ &&
            reply_->status == "ok") {
            art_matched_ = reply.matched;
            if (reply.matched.find(" / ") == std::string::npos && !daemon_.busy()) {
                check_as(reply.matched);
            } else {
                // Uniques that look alike: their prices, still named.
                reply_ = std::move(reply);
                request_icons();
            }
            changed();
        } else if (getenv("POE_WAYTRADE_DEBUG")) {
            poe_log("art match: %s %s", reply.status.c_str(), reply.message.c_str());
        }
    }
    send_runeshape();
    bool runeshape_over = false;
    if (runeshape_job_.valid() && runeshape_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::string request = runeshape_job_.get();
        if (runeshape_job_check_ != runeshape_check_) {
            // An earlier check's.
        } else if (request.empty()) {
            runeshape_over = true;
        } else {
            runeshape_client_.send_raw(request);
        }
    }
    // Tags on screen: is the panel still open?
    if (!rune_tags_.empty() && !demo_ && !waiting_ && !runeshape_client_.busy() && !runeshape_job_.valid() &&
        now >= runeshape_recheck_at_) {
        runeshape_recheck_at_ = now + std::chrono::milliseconds(500);
        capture_panel_ = PanelCapture::Title;
        runeshape_sent_ = false;
        capture_id_++;
        capture_wanted_ = true;
    }
    if (runeshape_client_.poll(&reply)) {
        if (!rune_tags_.empty()) {
            // A recheck: the tags go with the panel.
            if (reply.status != "found") clear_rune_tags();
        } else if (reply.status == "found") {
            // The title's there: its rewards' column, from the next frame.
            capture_panel_ = PanelCapture::Whole;
            runeshape_sent_ = false;
            capture_id_++;
            capture_wanted_ = true;
        } else if (reply.status != "no_panel" && reply.status != "error") {
            runeshape_reply_ = std::move(reply);
            if (waiting_) deadline_ = now;  // no copy is coming
            else if (runeshape_awaited_) show_runeshape();
        } else {
            if (reply.status == "error") poe_log("runeshape: %s", reply.message.c_str());
            runeshape_over = true;
        }
    }
    // A capture that never came (another was on its way): give up on it.
    if (runeshape_awaited_ && !runeshape_client_.busy() && !runeshape_job_.valid() &&
        now - runeshape_awaited_at_ > std::chrono::seconds(3))
        runeshape_over = true;
    if (runeshape_over && runeshape_awaited_) {
        runeshape_awaited_ = false;
        status_ = "Nothing was copied. Is the cursor over an item?";
        open();
    }
    if (opener_.poll(&reply) && reply.status != "ok") poe_log("open trade site: %s", reply.message.c_str());
    if (wiki_.poll(&reply)) poe_log("wiki: %s", reply.status == "ok" ? reply.title.c_str() : reply.message.c_str());
    if (sender_.poll(&reply) && reply.status != "ok") poe_log("daemon: %s", reply.message.c_str());
    if (!sender_.busy() && !outbox_.empty()) {
        sender_.send_raw(outbox_.front());
        outbox_.pop_front();
    }
    poll_history();
    poll_currency_search(now);
    if (icon_client_.poll(&reply)) {
        if (reply.status == "ok" && !reply.png.empty()) {
            icons_put(icon_pending_, base64_decode(reply.png));
            changed();  // the UI shows icons once they're here
        }
        icon_pending_.clear();
    }
    if (!icon_client_.busy() && icon_pending_.empty() && !icon_queue_.empty()) {
        auto [id, request] = icon_queue_.front();
        icon_queue_.pop_front();
        icon_pending_ = id;
        icon_client_.send_raw("ICON\n" + request);
    }
}

void PriceCheck::open_settings() {
    if (edit_) end_edit(false);
    set_visible(false);
    settings_.open();
}

void PriceCheck::apply_closing_rules(WaylandInput& input, int game_clicks, Clock::time_point now) {
    if (!visible_ || demo_) return;
    switch (mode_) {
    case Mode::Quick: {
        if (input.pointer_inside()) {
            mode_ = Mode::Pinned;
            left_panel_at_.reset();
            changed();
            break;
        }
        float x, y;
        if (!input.mods_held(hold_mods()) && has_anchor_ && input.game_pointer(&x, &y)) {
            float limit = kQuickCloseDistance * (float)input.scale();
            float dx = x - anchor_x_, dy = y - anchor_y_;
            if (dx * dx + dy * dy > limit * limit) set_visible(false);
        }
        break;
    }
    case Mode::Pinned:
        // Holding Ctrl keeps it open wherever the pointer goes.
        if (input.pointer_inside() || input.mods_held(hold_mods())) {
            left_panel_at_.reset();
        } else if (!left_panel_at_) {
            left_panel_at_ = now;
        } else if (now - *left_panel_at_ > kPinnedLeaveGrace) {
            set_visible(false);
        }
        break;
    case Mode::Locked:
        if (game_clicks > 0) set_visible(false);
        break;
    }
}

void PriceCheck::request_copy(WaylandInput& input, Mode mode, Purpose purpose) {
    if (!keyboard_.ok()) {
        status_ = keyboard_.error() +
                  (settings_.values().copy_check ? ". Press Ctrl+C on the item instead."
                                                 : ". Turn on Ctrl+C in the settings and press it on the item instead.");
        item_.reset();
        pending_mode_ = Mode::Locked;  // there's nothing to move toward
        pending_purpose_ = purpose == Purpose::Wiki ? Purpose::Price : purpose;
        open();
        return;
    }
    // The copy replaces the user's clipboard: save it first (or give up
    // waiting after a moment), and put it back afterwards.
    input.save_selection();
    copy_queued_ = true;
    copy_queued_until_ = Clock::now() + kClipboardSaveWait;
    pending_mode_ = mode;
    pending_purpose_ = purpose;
    if (input.selection_saved()) send_copy_keys(input);
}

void PriceCheck::send_copy_keys(WaylandInput& input) {
    copy_queued_ = false;
    restore_clipboard_ = true;
    Mode mode = pending_mode_;
    Purpose purpose = pending_purpose_;
    // Ctrl+C: PoE copies the advanced description (mod headers with tiers,
    // affix names and roll ranges), the same as Ctrl+Alt+C. PoE2's Ctrl+C
    // copies the plain one, so there it's Ctrl+Alt+C (Alt: the game's
    // default "show advanced mods" key). The user may still be holding Ctrl
    // or Alt from the hotkey; only press them if not.
    if (test_copy_) {
        poe_log("test copy: would press %s now", is_poe2() ? "Ctrl+Alt+C" : "Ctrl+C");
        begin_wait(input, mode, purpose, Clock::now() + std::chrono::seconds(5));
        return;
    }
    we_pressed_ctrl_ = !input.ctrl_held();
    if (we_pressed_ctrl_) keyboard_.key(KEY_LEFTCTRL, true);
    we_pressed_alt_ = is_poe2() && !input.alt_held();
    if (we_pressed_alt_) keyboard_.key(KEY_LEFTALT, true);
    keyboard_.key(KEY_C, true);
    keyboard_.sync();
    release_pending_ = true;
    begin_wait(input, mode, purpose, Clock::now() + kCopyTimeout);
}

void PriceCheck::begin_wait(WaylandInput& input, Mode mode, Purpose purpose, Clock::time_point deadline) {
    waiting_ = true;
    seq_at_request_ = input.clipboard_seq();
    deadline_ = deadline;
    pending_mode_ = mode;
    pending_purpose_ = purpose;
    pending_anchor_ = input.game_pointer(&pending_x_, &pending_y_);
    // The item's art, in case it's an unidentified unique: only now, while
    // the game still shows it under the cursor.
    capture_id_++;
    capture_.reset();
    capture_wanted_ = pending_anchor_;
    capture_x_ = pending_x_;
    capture_y_ = pending_y_;
    art_sent_ = false;
    art_matched_.clear();
    bool panel = capture_wanted_ && is_poe2() && purpose == Purpose::Price;
    capture_panel_ = panel ? PanelCapture::Title : PanelCapture::None;
    runeshape_check_++;
    clear_rune_tags();
    runeshape_client_.cancel();
    runeshape_sent_ = false;
    runeshape_reply_.reset();
    runeshape_awaited_ = false;
}

bool PriceCheck::capture_wanted(uint64_t* id, float* x, float* y) const {
    if (!capture_wanted_) return false;
    *id = capture_id_;
    *x = capture_x_;
    *y = capture_y_;
    return true;
}

void PriceCheck::capture_taken(uint64_t id, FrameCapture capture) {
    if (id == capture_id_) capture_ = std::move(capture);
}

// Sends the pixels around the item, as big as the item can be (plus half a
// cell), once both they and a price reply that asks for them are here.
// Cells over 40 px are averaged down: the daemon compares at ~48 px.
void PriceCheck::match_art() {
    if (art_sent_ || !capture_ || !item_ || !reply_ || reply_->status != "ok" || reply_->art_width <= 0) return;
    art_sent_ = true;
    art_check_ = check_id_;
    const FrameCapture& c = *capture_;
    float half_w = (reply_->art_width + 0.5f) * c.cell, half_h = (reply_->art_height + 0.5f) * c.cell;
    int x0 = std::max(0, (int)(c.cursor_x - half_w)), x1 = std::min(c.width, (int)(c.cursor_x + half_w) + 1);
    int y0 = std::max(0, (int)(c.cursor_y - half_h)), y1 = std::min(c.height, (int)(c.cursor_y + half_h) + 1);
    int k = std::max(1, (int)(c.cell / 40.0f));
    int w = (x1 - x0) / k, h = (y1 - y0) / k;
    if (w <= 0 || h <= 0) return;
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int ch = 0; ch < 3; ch++) {
                int sum = 0;
                for (int dy = 0; dy < k; dy++)
                    for (int dx = 0; dx < k; dx++)
                        sum += c.rgb[((size_t)(y0 + y * k + dy) * c.width + (x0 + x * k + dx)) * 3 + ch];
                rgb[((size_t)y * w + x) * 3 + ch] = (uint8_t)(sum / (k * k));
            }
    char header[96];
    snprintf(header, sizeof(header), "%d %d %.1f %.1f %.2f", w, h, (c.cursor_x - x0) / k, (c.cursor_y - y0) / k,
             c.cell / k);
    // POE_WAYTRADE_ART_DUMP=<file.ppm>: the pixels sent, for checking what
    // the match sees (the header's cursor and cell size in a comment).
    if (const char* path = getenv("POE_WAYTRADE_ART_DUMP")) {
        if (FILE* f = fopen(path, "wb")) {
            fprintf(f, "P6\n# %s\n%d %d\n255\n", header, w, h);
            fwrite(rgb.data(), 1, rgb.size(), f);
            fclose(f);
            poe_log("art match pixels saved to %s (%s)", path, header);
        }
    }
    art_client_.request_art_match(header, base64_encode(rgb.data(), rgb.size()), item_text_);
}

// Makes the panel's place into a request, once it's captured, while the
// copy is still awaited (or the panel's reply is): the title's strip, grey,
// to look for the title in; or the rewards' column, to read. On another
// thread: update() sends it when it's done.
void PriceCheck::send_runeshape() {
    if (runeshape_sent_ || capture_panel_ == PanelCapture::None || !capture_ || capture_->panel_raw.empty()) return;
    if (!waiting_ && !runeshape_awaited_ && rune_tags_.empty()) return;
    if (runeshape_job_.valid()) return;  // an earlier check's, nearly done
    runeshape_sent_ = true;
    runeshape_job_check_ = runeshape_check_;
    FrameCapture& c = *capture_;
    bool title = capture_panel_ == PanelCapture::Title;
    if (!title) {
        runeshape_x_ = (float)c.panel_x;
        runeshape_y_ = (float)c.panel_y;
        runeshape_frame_height_ = c.frame_height;
    }
    runeshape_job_ = std::async(std::launch::async, [raw = std::move(c.panel_raw), to_rgb = c.panel_to_rgb,
                                                     w = c.panel_width, h = c.panel_height, fh = c.frame_height,
                                                     title]() -> std::string {
        size_t n = (size_t)w * h;
        std::vector<uint8_t> rgb(n * 3);
        if (!to_rgb || !to_rgb(raw.data(), n, rgb.data())) return "";
        std::string size = std::to_string(w) + " " + std::to_string(h);
        if (!title) return "RUNESHAPE\n" + size + "\n" + base64_encode(rgb.data(), rgb.size());
        std::vector<uint8_t> grey(n);
        for (size_t i = 0; i < n; i++) {
            const uint8_t* p = &rgb[i * 3];
            grey[i] = (uint8_t)((p[0] * 3 + p[1] * 6 + p[2]) / 10);
        }
        return "RUNETITLE\n" + size + " " + std::to_string(fh) + "\n" + base64_encode(grey.data(), grey.size());
    });
    c.panel_raw = {};
}

// The panel's rewards' price tags, beside their rows; or, if none were
// read (or prices are still loading), the panel saying so.
void PriceCheck::show_runeshape() {
    runeshape_awaited_ = false;
    PriceReply r = std::move(*runeshape_reply_);
    runeshape_reply_.reset();
    if (r.status != "ok" || r.rune_rows.empty()) {
        item_.reset();
        reply_.reset();
        status_ = !r.message.empty() ? r.message : "Couldn't read the Runeshape panel";
        open();
        return;
    }
    double best = 0;
    for (const RuneRow& row : r.rune_rows) best = std::max(best, row.chaos);
    float gap = kRuneTagGap * (float)runeshape_frame_height_;
    rune_tags_.clear();
    for (const RuneRow& row : r.rune_rows)
        rune_tags_.push_back({runeshape_x_ + row.right + gap, runeshape_y_ + row.middle, row.chaos, row.divine,
                              row.label, best > 0 && row.chaos >= best});
    runeshape_recheck_at_ = Clock::now() + std::chrono::milliseconds(500);
    want_icon(small_unit_id());
    want_icon("divine");
    changed();
}

void PriceCheck::clear_rune_tags() {
    if (rune_tags_.empty()) return;
    rune_tags_.clear();
    if (capture_panel_ == PanelCapture::Title && !waiting_) capture_panel_ = PanelCapture::None;
    changed();
}

void PriceCheck::wait_for_clipboard(WaylandInput& input, Clock::time_point now) {
    if (input.clipboard_seq() != seq_at_request_) {
        waiting_ = false;
        runeshape_client_.cancel();  // an item: the panel (if any) doesn't matter
        runeshape_reply_.reset();
        capture_panel_ = PanelCapture::None;
        runeshape_check_++;
        if (std::exchange(restore_clipboard_, false)) input.restore_selection();
        if (pending_purpose_ == Purpose::Wiki) {
            // Only the browser opens; the panel says why when it can't.
            if (parse_item_text(input.clipboard_text())) {
                wiki_.send_raw("WIKI\n" + input.clipboard_text());
                return;
            }
            pending_purpose_ = Purpose::Price;
        }
        item_ = parse_item_text(input.clipboard_text());
        status_ = item_ ? "" : "Copied text isn't a PoE item";
        reply_.reset();
        other_reply_.reset();
        item_text_ = input.clipboard_text();
        if (item_) pending_purpose_ = default_purpose(*item_);
        if (item_) pending_purpose_ == Purpose::Map ? daemon_.request_map(item_text_) : daemon_.request(item_text_);
        open();
    } else if (now > deadline_) {
        waiting_ = false;
        if (std::exchange(restore_clipboard_, false)) input.forget_saved_selection();
        item_.reset();
        reply_.reset();
        status_ = "Nothing was copied. Is the cursor over an item?";
        if (pending_purpose_ == Purpose::Wiki) pending_purpose_ = Purpose::Price;
        // The Runeshape panel, if its reply is in or still to come: its tags
        // instead of the panel (which opens only to say what went wrong).
        if (runeshape_reply_) {
            show_runeshape();
            return;
        }
        if (runeshape_client_.busy() || runeshape_job_.valid() ||
            (capture_panel_ != PanelCapture::None && !runeshape_sent_)) {
            runeshape_awaited_ = true;
            runeshape_awaited_at_ = now;
            return;
        }
        open();
    }
}

// Shows the panel for a new check, in the mode and at the place the hotkey
// asked for.
void PriceCheck::open() {
    if (edit_) end_edit(false);
    settings_.close();
    demo_ = demo_ && check_id_ == 0;  // a real check ends the demo
    mode_ = pending_mode_;
    purpose_ = pending_purpose_;
    has_anchor_ = pending_anchor_;
    anchor_x_ = pending_x_;
    anchor_y_ = pending_y_;
    check_id_++;
    visible_ = true;
    changed();
}

void PriceCheck::lock() {
    if (!visible_ || mode_ == Mode::Locked) return;
    mode_ = Mode::Locked;
    left_panel_at_.reset();
    changed();
}

void PriceCheck::set_visible(bool v) {
    if (visible_ == v) return;
    visible_ = v;
    if (getenv("POE_WAYTRADE_DEBUG")) poe_log("price check: %s (mode %d)", v ? "shown" : "hidden", (int)mode_);
    changed();
}

// Nothing is searched until the user asks: every search counts against
// GGG's rate limit.
void PriceCheck::toggle_filter(int index) {
    if (!reply_ || reply_->status != "trade") return;
    for (TradeFilter& f : reply_->filters)
        if (f.index == index) f.enabled = !f.enabled;
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::set_bounds(int index, double min, double max) {
    if (!reply_ || reply_->status != "trade") return;
    for (TradeFilter& f : reply_->filters) {
        if (f.index != index) continue;
        auto text = [&](double v) {
            if (v < 0) return std::string();
            char buf[32];
            snprintf(buf, sizeof(buf), f.step < 1 ? "%.2f" : "%.0f", v);
            return std::string(buf);
        };
        std::string min_text = text(min), max_text = text(max);
        if (f.min == min_text && f.max == max_text) return;
        f.min = min_text;
        f.max = max_text;
    }
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::edit_bounds(int index, int field) {
    if (!reply_ || reply_->status != "trade") return;
    field = field == 1 ? 1 : 0;
    if (edit_ && edit_->index == index) {  // the other half of the same filter
        if (edit_->field != field) {
            edit_->field = field;
            edit_->fresh = true;
            changed();
        }
        return;
    }
    if (!grab_.supported()) {
        status_ = "Typing needs a compositor with layer-shell (KDE Plasma, Sway, Hyprland). Use the wheel or the slider.";
        changed();
        return;
    }
    // Moving to another filter keeps what was typed, and the keyboard.
    if (edit_) {
        BoundsEdit old = *edit_;
        if (!begin_edit(index, field)) return;
        if (old.typed) apply_typed(old);
        return;
    }
    if (!begin_edit(index, field)) return;
    grab_.take();
    status_.clear();
}

bool PriceCheck::begin_edit(int index, int field) {
    auto f = std::find_if(reply_->filters.begin(), reply_->filters.end(),
                          [&](const TradeFilter& f) { return f.index == index; });
    if (f == reply_->filters.end() || f->min.empty()) return false;  // a yes/no filter
    lock();
    edit_ = BoundsEdit{index, field, f->min, f->max, true, false};
    changed();
    return true;
}

void PriceCheck::apply_edit() {
    if (edit_) end_edit(edit_->typed);
}

void PriceCheck::tab_edit(int dir) {
    // Within the filter: minimum -> maximum, or back.
    if ((dir > 0) == (edit_->field == 0)) {
        edit_->field = 1 - edit_->field;
        edit_->fresh = true;
        return;
    }
    auto at = std::find(tab_order_.begin(), tab_order_.end(), edit_->index);
    if (at == tab_order_.end() || tab_order_.size() < 2) {
        edit_->field = 1 - edit_->field;  // nowhere else to go
        edit_->fresh = true;
        return;
    }
    // On to the next filter (or the previous one's maximum), round the ends.
    int n = (int)tab_order_.size();
    int next = tab_order_[((at - tab_order_.begin()) + dir + n) % n];
    BoundsEdit old = *edit_;
    if (!begin_edit(next, dir > 0 ? 0 : 1)) return;
    if (old.typed) apply_typed(old);
}

// Number keys only, so the keyboard layout doesn't matter: the top row
// (shifted or not, for AZERTY) and the keypad.
static char key_char(uint32_t code) {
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
    case KEY_DOT: case KEY_COMMA: case KEY_KPDOT: case KEY_KPCOMMA: return '.';
    default: return 0;
    }
}

void PriceCheck::handle_edit_keys() {
    std::vector<KeyboardGrab::Key> keys = grab_.take_keys();
    if (!edit_ || keys.empty()) return;
    for (const KeyboardGrab::Key& k : keys) {
        std::string& text = edit_->field == 0 ? edit_->min : edit_->max;
        if (char c = key_char(k.code)) {
            if (edit_->fresh) text.clear();
            edit_->fresh = false;
            bool ok = c != '.' || text.find('.') == std::string::npos;
            if (ok && text.size() < 9) text += c;
            edit_->typed = true;
        } else if (k.code == KEY_BACKSPACE) {
            if (edit_->fresh) text.clear();
            else if (!text.empty()) text.pop_back();
            edit_->fresh = false;
            edit_->typed = true;
        } else if (k.code == KEY_DELETE) {
            text.clear();
            edit_->fresh = false;
            edit_->typed = true;
        } else if (k.code == KEY_TAB) {
            tab_edit(k.shift ? -1 : 1);
        } else if (k.code == KEY_ENTER || k.code == KEY_KPENTER) {
            end_edit(true);
            search();
            return;
        } else if (k.code == KEY_ESC) {
            end_edit(false);
            return;
        }
    }
    changed();
}

// Applying ticks the filter: typing a minimum means searching with it. An
// empty maximum is none; an empty minimum keeps the one there was (the
// daemon fills in its default for an empty one).
void PriceCheck::end_edit(bool apply) {
    std::optional<BoundsEdit> edit = std::exchange(edit_, std::nullopt);
    grab_.release();
    changed();
    if (edit) poe_log("bounds edit: filter %d %s, typed \"%s\" / \"%s\"", edit->index, apply ? "applied" : "cancelled",
                      edit->min.c_str(), edit->max.c_str());
    if (apply && edit) apply_typed(*edit);
}

void PriceCheck::apply_typed(const BoundsEdit& edit) {
    if (!reply_ || reply_->status != "trade") return;
    for (TradeFilter& f : reply_->filters) {
        if (f.index != edit.index) continue;
        auto number = [](const std::string& s, double fallback) {
            char* end = nullptr;
            double v = strtod(s.c_str(), &end);
            return (s.empty() || end == s.c_str()) ? fallback : v;
        };
        double min = number(edit.min, atof(f.min.c_str()));
        double max = number(edit.max, -1);
        if (max >= 0 && max < min) std::swap(min, max);
        if (!f.enabled) {
            f.enabled = true;
            stale_ = reply_->searched;
        }
        set_bounds(edit.index, min, max);
        changed();
    }
}

bool PriceCheck::can_switch_view() const {
    return item_ && is_map_like(*item_);
}

void PriceCheck::switch_view() {
    // Not while a search is out: its answer would land in the wrong view.
    if (!can_switch_view() || daemon_.busy()) return;
    purpose_ = purpose_ == Purpose::Map ? Purpose::Price : Purpose::Map;
    std::swap(reply_, other_reply_);
    std::swap(stale_, other_stale_);
    status_.clear();
    if (!reply_) purpose_ == Purpose::Map ? daemon_.request_map(item_text_) : daemon_.request(item_text_);
    // The panel changes size; a quick look could slip out from under the
    // pointer and close.
    mode_ = Mode::Locked;
    changed();
}

void PriceCheck::want_icon(const std::string& id) {
    if (id.empty() || icons_get(id) || !icons_requested_.insert(id).second) return;
    icon_queue_.push_back({id, id});
}

void PriceCheck::request_icons() {
    if (!reply_) return;
    auto want = [&](const std::string& id, const std::string& request) {
        if (id.empty() || icons_get(id) || !icons_requested_.insert(id).second) return;
        icon_queue_.push_back({id, request});
    };
    if (reply_->summary) want(reply_->summary->currency_id, reply_->summary->currency_id);
    // poe.ninja prices: their own card, or the one on a unique's trade panel
    for (const PriceLine& p : reply_->prices) want(price_icon(p), price_icon(p));
    for (const TradeListing& l : reply_->listings) want(l.currency_id, l.currency_id);
    for (const PriceReply::Rate& r : reply_->rates) want(r.currency, r.currency), want(r.unit, r.unit);
    // The listings' "Price" header names the currencies it keeps to.
    if (reply_->status == "trade" && reply_->searched)
        for (const char* id : {small_unit_id(), "divine", "chaos"}) want(id, id);
    // Listed items' images, and the socket sprite sheet, for their previews:
    // after the prices' icons.
    for (const TradeListing& l : reply_->listings)
        for (const auto& line : l.preview)
            if (line.kind == "icon") want(item_icon_id(line.text), line.text);
            else if (line.kind == "sockets") want(kSocketSprite, kSocketSprite);
}

void PriceCheck::set_base_only(bool base_only) {
    // The base item preset always searches the exact base.
    if (!reply_ || reply_->status != "trade" || reply_->preset == "base" || reply_->base_only == base_only) return;
    reply_->base_only = base_only;
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::toggle_preset() {
    if (!reply_ || reply_->status != "trade" || !reply_->base_preset || daemon_.busy()) return;
    status_.clear();
    daemon_.request_prepare(reply_->preset == "base" ? "normal" : "base", item_text_);
    changed();
}

void PriceCheck::toggle_corrupted() {
    if (!reply_ || reply_->status != "trade") return;
    std::string& c = reply_->corrupted;
    c = c != "any" ? "any" : reply_->item_corrupted ? "yes" : "no";
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::toggle_six_link() {
    if (!reply_ || reply_->status != "trade" || !reply_->six_link_offered) return;
    reply_->six_link = !reply_->six_link;
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::check_as(const std::string& name) {
    // The trade search an identified one gets; the list stays meanwhile.
    item_text_ = with_name(item_text_, name);
    item_ = parse_item_text(item_text_);
    other_reply_.reset();
    daemon_.request(item_text_);
    changed();
}

std::vector<int> PriceCheck::week_ranges(size_t days) {
    std::vector<int> ranges = {0};
    if (days > 30) ranges.push_back(1);
    if (days > 7) ranges.push_back(2);
    return ranges;
}

void PriceCheck::cycle_week_range(const std::string& ref) {
    if (ref.empty()) return;
    if (history(ref)) return advance_week_range();
    // Fetched once, then each click moves on.
    if (history_client_.busy()) return;
    history_pending_ = ref;
    advance_on_history_ = true;
    week_check_ = check_id_;
    history_client_.send_raw("HISTORY\n" + ref);
    changed();  // "loading…"
}

void PriceCheck::advance_week_range() {
    std::vector<int> ranges = week_ranges(history_ ? history_->values.size() : 0);
    int now = week_range();
    auto at = std::find(ranges.begin(), ranges.end(), now);
    week_range_ = at == ranges.end() || at + 1 == ranges.end() ? 0 : *(at + 1);
    week_check_ = check_id_;
    changed();
}

void PriceCheck::poll_history() {
    PriceReply reply;
    if (history_client_.poll(&reply)) {
        bool ok = reply.status == "ok" && !reply.history.values.empty();
        if (ok) {
            history_ref_ = history_pending_;
            history_ = std::move(reply.history);
        } else {
            poe_log("history %s: %s", history_pending_.c_str(),
                    reply.message.empty() ? reply.status.c_str() : reply.message.c_str());
        }
        if (std::exchange(advance_on_history_, false) && ok && week_check_ == check_id_) advance_week_range();
        changed();
    }
    // POE_WAYTRADE_DEMO_RANGE=<n>: a demo item's graph clicked n times.
    if (demo_ && demo_range_clicks_ > 0 && reply_ && !history_client_.busy()) {
        for (const PriceLine& p : reply_->prices) {
            if (p.history_ref.empty()) continue;
            demo_range_clicks_--;
            cycle_week_range(p.history_ref);
            break;
        }
    }
}

void PriceCheck::pick_unique(int index) {
    if (!reply_ || reply_->status != "ok" || index < 0 || index >= (int)reply_->prices.size() || daemon_.busy())
        return;
    std::string name = reply_->prices[index].unique;
    if (name.empty()) return;
    lock();
    check_as(name);
}

void PriceCheck::toggle_unidentified() {
    if (!reply_ || reply_->status != "trade" || !reply_->unidentified_offered) return;
    reply_->unidentified = !reply_->unidentified;
    stale_ = reply_->searched;
    changed();
}

void PriceCheck::cycle_currency(bool backward) {
    if (!reply_ || reply_->status != "trade" || !reply_->searched || daemon_.busy()) return;
    reply_->currency = backward ? prev_currency(reply_->currency) : next_currency(reply_->currency);
    currency_search_at_ = Clock::now() + kCurrencyDelay;
    currency_check_ = check_id_;
    changed();
}

// Waits while the panel is hidden, shows the item's map check, or a filter
// is being typed in; another item, or its filters started over, drops it.
void PriceCheck::poll_currency_search(Clock::time_point now) {
    if (!currency_search_at_) return;
    if (currency_check_ != check_id_) return currency_search_at_.reset();
    if (now < *currency_search_at_ || !visible_ || edit_ || daemon_.busy() || !reply_ || reply_->status != "trade") return;
    currency_search_at_.reset();
    if (reply_->searched) search();
}

void PriceCheck::cycle_price_unit(const std::string& priced) {
    price_unit_ = next_price_unit(price_unit_);
    if (price_unit_ == priced) price_unit_ = next_price_unit(price_unit_);
    changed();
}

std::vector<TradeFilter> PriceCheck::enabled_filters() const {
    std::vector<TradeFilter> enabled;
    for (const TradeFilter& f : reply_->filters)
        if (f.enabled) enabled.push_back(f);
    return enabled;
}

void PriceCheck::search() {
    apply_edit();
    if (!reply_ || reply_->status != "trade" || daemon_.busy()) return;
    currency_search_at_.reset();  // this is it
    std::vector<TradeFilter> enabled = enabled_filters();
    status_.clear();
    daemon_.request_trade(enabled, reply_->base_only, reply_->corrupted, reply_->preset, reply_->listing_status,
                          reply_->six_link, reply_->unidentified, reply_->currency, item_text_);
    changed();
}

void PriceCheck::cycle_mod(int index, bool backward) {
    if (!reply_ || reply_->status != "map" || index < 0 || index >= (int)reply_->map_mods.size()) return;
    MapMod& mod = reply_->map_mods[index];
    size_t slot = std::clamp(reply_->profile, 1, 3) - 1;
    while (mod.marks.size() < 3) mod.marks += '-';
    static const std::string order = "-dwg";
    size_t at = order.find(mod.marks[slot]);
    if (at == std::string::npos) at = 0;
    char next = order[(at + (backward ? order.size() - 1 : 1)) % order.size()];
    mod.marks[slot] = next;
    outbox_.push_back("MAPMARK\n" + std::to_string(slot + 1) + "\n" + next + "\n" + mod.key);
    changed();
}

void PriceCheck::set_profile(int profile) {
    if (!reply_ || reply_->status != "map" || profile < 1 || profile > 3 || profile == reply_->profile) return;
    reply_->profile = profile;
    outbox_.push_back("MAPPROFILE\n" + std::to_string(profile));
    changed();
}

// The filters as they are now, searched or not.
void PriceCheck::open_trade() {
    apply_edit();
    if (!reply_ || reply_->status != "trade") return;
    opener_.open_trade(enabled_filters(), reply_->base_only, reply_->corrupted, reply_->preset, reply_->listing_status,
                       reply_->six_link, reply_->unidentified, reply_->currency, item_text_);
}
