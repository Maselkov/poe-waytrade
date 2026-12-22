#include "ui.h"
#include "assets.h"
#include "game.h"
#include "icons.h"
#include "layer.h"
#include "price_check.h"
#include "rml_renderer.h"
#include "screen_scan.h"
#include "settings_page.h"
#include "sparkline.h"
#include "version.h"

#include <RmlUi/Core.h>

#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace {

// Listing previews: an inventory cell of the item's image (dp; the image's
// own pixels).
constexpr float kPreviewCell = 47;

const char* const kPriceDoc = "ui/price_check.rml";
const char* const kMapDoc = "ui/map_check.rml";
const char* const kDebugDoc = "ui/debug.rml";
const char* const kSettingsDoc = "ui/settings.rml";
const char* const kToastDoc = "ui/toast.rml";
const char* const kScanDoc = "ui/scan_labels.rml";
const char* const kRollerDoc = "ui/map_roller.rml";
const char* const kRuneDoc = "ui/rune_labels.rml";
const char* const kDocuments[] = {kScanDoc, kRuneDoc, kPriceDoc, kMapDoc, kSettingsDoc, kRollerDoc, kToastDoc, kDebugDoc};

// The start-up notice: shown once the daemon has answered (or after a
// moment without it), for a few seconds, fading out. While prices load it
// stays, and once they're in (or failed) it stays a little longer to say so;
// an error longer still, to be read.
constexpr double kToastWait = 3.0, kToastShow = 6.0, kToastIn = 0.45, kToastFade = 0.5;
constexpr double kToastReadyLinger = 3.0, kToastErrorLinger = 8.0;

// ---- RmlUi interfaces ------------------------------------------------------

class System final : public Rml::SystemInterface {
public:
    double GetElapsedTime() override {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
    }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (type <= Rml::Log::LT_WARNING) poe_log("ui: %s", message.c_str());
        return true;
    }
    void SetMouseCursor(const Rml::String& name) override { cursor = name; }

    Rml::String cursor;

private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

// RCSS has no variables, so theme files declare `@define $name value;` and
// we substitute them when the file is read.
std::string substitute_defines(const std::string& src) {
    std::vector<std::pair<std::string, std::string>> defines;
    std::string out;
    std::istringstream lines(src);
    for (std::string line; std::getline(lines, line);) {
        size_t start = line.find_first_not_of(" \t");
        if (start != std::string::npos && line.compare(start, 8, "@define ") == 0) {
            std::istringstream def(line.substr(start + 8));
            std::string name, value;
            def >> name;
            std::getline(def, value);
            value = value.substr(value.find_first_not_of(" \t") == std::string::npos ? value.size()
                                                                                        : value.find_first_not_of(" \t"));
            while (!value.empty() && (value.back() == ';' || value.back() == ' ' || value.back() == '\r'))
                value.pop_back();
            defines.emplace_back(name, value);
            continue;
        }
        out += line + "\n";
    }
    // Longest names first, so $text doesn't eat part of $text-strong.
    std::sort(defines.begin(), defines.end(), [](auto& a, auto& b) { return a.first.size() > b.first.size(); });
    for (auto& [name, value] : defines)
        for (size_t pos = 0; (pos = out.find(name, pos)) != std::string::npos; pos += value.size())
            out.replace(pos, name.size(), value);
    return out;
}

// Serves assets from POE_WAYTRADE_UI_DIR when set (for live editing),
// otherwise from the copies built into the layer.
class Files final : public Rml::FileInterface {
public:
    Files() {
        if (const char* dir = getenv("POE_WAYTRADE_UI_DIR")) dev_dir = dir;
    }

    std::string dev_dir;

    bool read(const std::string& path, std::string* out) const {
        if (!dev_dir.empty()) {
            std::ifstream f(dev_dir + "/" + path, std::ios::binary);
            if (f) {
                *out = std::string(std::istreambuf_iterator<char>(f), {});
                return true;
            }
        }
        for (size_t i = 0; i < embedded_file_count; i++) {
            if (path == embedded_files[i].path) {
                out->assign((const char*)embedded_files[i].data, embedded_files[i].size);
                return true;
            }
        }
        return false;
    }

    Rml::FileHandle Open(const Rml::String& path) override {
        auto* f = new Open_;
        if (!read(path, &f->data)) {
            delete f;
            return 0;
        }
        if (path.size() > 5 && path.compare(path.size() - 5, 5, ".rcss") == 0) f->data = substitute_defines(f->data);
        return reinterpret_cast<Rml::FileHandle>(f);
    }
    void Close(Rml::FileHandle h) override { delete reinterpret_cast<Open_*>(h); }
    size_t Read(void* buffer, size_t size, Rml::FileHandle h) override {
        auto* f = reinterpret_cast<Open_*>(h);
        size = std::min(size, f->data.size() - f->pos);
        memcpy(buffer, f->data.data() + f->pos, size);
        f->pos += size;
        return size;
    }
    bool Seek(Rml::FileHandle h, long offset, int origin) override {
        auto* f = reinterpret_cast<Open_*>(h);
        long base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? (long)f->pos : (long)f->data.size();
        long pos = base + offset;
        if (pos < 0 || pos > (long)f->data.size()) return false;
        f->pos = pos;
        return true;
    }
    size_t Tell(Rml::FileHandle h) override { return reinterpret_cast<Open_*>(h)->pos; }

private:
    struct Open_ {
        std::string data;
        size_t pos = 0;
    };
};

// ---- the data model ---------------------------------------------------------

// An exchange rate of the panel's: "1 [div] = 380 [ex]". An icon
// id is set only once the icon is in; until then, the short name shows.
struct UiRate {
    Rml::String amount, icon, name, unit_icon, unit_name;
};
// A row of the price card: a label on the left, the price on the right
// ("93" and the chaos icon), and a faint line under it about where the price
// comes from. poe.ninja's rows come first; the last row is the answer
// (a stack's total, or the trade search's estimate), in bigger type below a
// rule.
struct UiPriceRow {
    Rml::String label;
    Rml::String main;  // the amount, or amount and currency until its icon arrives
    Rml::String icon;  // currency id, once its icon has arrived
    Rml::String sub;   // a divine price in chaos
    Rml::String note;  // in place of a price: "Search to price this item"
    Rml::String meta;
    // poe.ninja's confidence in the price: "low", "medium" or empty, and
    // what its mark's tooltip says.
    Rml::String conf, conf_head, conf_tip;
    bool answer = false, rule = false, stale = false;
    int pick = -1;  // an unidentified unique's candidate: its index, to click
    // The price's last week (<sparkline>), when poe.ninja has 3 days of it:
    // a small graph in the row, or a large one under it when the panel
    // prices one item (place_weeks).
    Rml::String week;         // the days, in percent: "0,33.8,,146.7"
    Rml::String week_labels;  // each day's readout, '|' between: "3 days ago · 91.8 div"
    Rml::String week_change;  // "▲ 267%"
    Rml::String week_days;    // "7 days", or "3 of 7 days" with gaps
    Rml::String week_foot;    // under the large graph: "low 37.2 · high 136.7"
    Rml::String week_after;   // after the small graph's change, in the row's line: " 7d · 72 listed"
    bool week_up = false, week_dashed = false;
    bool week_mini = false, week_big = false;
    // The large graph's range is clicked through (PriceCheck::week_range):
    // where the price's whole history is, whether there's more to see, and
    // whether it's being fetched.
    Rml::String history_ref;
    bool week_cycles = false, week_loading = false;
    // For a conversion (reprice_row): the price's worth in the small unit,
    // and the id of the currency it's shown in.
    double worth = -1;
    Rml::String shown;
    Rml::Vector<UiRate> values;  // on hover: its worth in the others (other_values)
    Rml::String priced;  // the currency it's priced in, before conversion
    // The trade search's estimate: not converted on a click, as
    // poe.ninja's prices are (its currency is the listings').
    bool trade = false;
};
struct UiFilter {
    int index = 0;
    bool enabled = false;
    Rml::String label, min;
    Rml::String bounds;            // "≤ 220", for a filter with only a maximum
    // A filter with a minimum shows its bounds as two halves, each clicked
    // to type into (PriceCheck::edit_bounds) and scrolled to step: the
    // minimum, and the maximum ("max" in faint text when there's none).
    bool split = false;
    Rml::String lo, hi;
    bool hi_empty = false;
    int edit_field = -1;  // the half being typed into; -1: none
    float min_pct = 0, max_pct = 100;  // handle positions on the slider
    float roll_pct = -1;               // the item's own value; < 0: none
    bool has_slider = false, max_roll = false;
    bool has_max = false;  // a maximum is set: its handle shows; else the fill runs open to the end
    Rml::String tier;     // "T1"; empty: none
    Rml::String increased;  // "+20%": what a catalyst raised the mod by; empty: none
    Rml::String section;  // weapon | base | armour | total | enchant | implicit | exarch | eater | corruption | mod | fractured | crafted | veiled | map | shaper, elder, ... (influence)
};
struct UiGroup {
    Rml::String label;
    Rml::Vector<UiFilter> filters;
};
struct UiPreviewLine {
    Rml::String kind, text;  // kind: enchant, implicit, explicit, ..., divider
    Rml::String tier;        // "T1"; empty: none
};
// A socket or link drawn over a listed item's image: a part ("x y w h", in
// pixels) of the socket sprite sheet, placed in dp from the image's top left.
struct UiSprite {
    float x = 0, y = 0, w = 0, h = 0;
    Rml::String rect;
};
struct UiListing {
    Rml::String price, sub, age, count, icon;
    Rml::String gem_level, gem_quality;  // a gem's, in their own columns
    Rml::Vector<Rml::String> cols;       // its values for the filters' columns
    bool old = false;                    // listed a day or more ago
    // Hover preview of the first listed item.
    bool has_preview = false;
    Rml::String rarity, name, base, meta, more;
    Rml::String item_icon;  // icons.h id, once the image has arrived
    float icon_w = 0, icon_h = 0;  // dp
    Rml::Vector<UiSprite> sockets;  // then the links, drawn over them
    Rml::Vector<UiPreviewLine> lines;
    // For its hover: its worth in the small unit, the id of the currency
    // it's in, and its worth in the others (other_values).
    double worth = -1;
    Rml::String shown;
    Rml::Vector<UiRate> values;
};

// A column over the listings: a searched filter's short name, and its label
// in full (shown on hover).
struct UiColumn {
    Rml::String name, full;
};


struct UiMapStat {
    Rml::String label, value;
};
struct UiMapMod {
    int index = 0;      // into the reply's mods, for cycle_mod
    Rml::String text;
    Rml::String mark;   // deadly | warning | good | "" (CSS class)
    Rml::String tag;    // Deadly | Warning | Good | ""
};

// Settings page
struct UiHotkey {
    int index = 0;  // SettingsPage::Action
    Rml::String label, desc, key;
    Rml::String old;    // the key it had, for the warning's "Keep"
    Rml::String state;  // capturing | warned | off | ""
    bool can_clear = false;
};
struct UiAbout {
    Rml::String label, value;
};
// A map check atlas number on the settings page (SettingsPage::EffectField).
struct UiEffect {
    int index = 0;
    Rml::String label, value;
    bool editing = false;
};
struct UiLeague {
    Rml::String value, label, now;
    bool on = false;
};
// A map roller property: ticked, its minimum, and what the atlas tree makes
// of that minimum.
struct UiWant {
    int index = 0;
    Rml::String label, value, hint;
    bool on = false, editing = false;
};

struct Model {
    Rml::String name, base, subtitle, rarity;
    Rml::String state;  // status | prices | trade
    Rml::String status, total, hint;
    bool status_error = false, searching = false, closable = false;
    // Trade search options
    // The base and corruption chips name the item's own base and state, and
    // are lit when the search keeps to it (dim: any base of the category, any
    // corruption).
    Rml::String base_label, corrupted_label, corrupted_kind;  // kind: yes | no
    bool has_base = false, corrupted_on = false;
    bool six_link_offered = false, six_link_on = false;  // the 6-link chip
    bool unid_offered = false, unid_on = false;          // the unidentified chip
    // The listings' currency (orbs | small | divine | chaos | any): the
    // "Price" header shows the icons of the currencies it keeps to, and
    // says on hover what a click switches to. An icon id is set only once
    // the icon is in: an <img> drawn before that stays blank, and so does
    // every other one with the same source.
    Rml::String currency, currency_tip;
    Rml::Vector<Rml::String> currency_icons;
    // The main currencies' exchange rates: a row under the title on a
    // currency's page (rates_row), else on hover over a price.
    Rml::Vector<UiRate> rates;
    bool rates_row = false;
    bool base_preset = false, preset_base = false;  // offered / active
    bool base_only = false, searched = false, stale = false;
    // The price card, and its source line when poe.ninja alone prices the item
    Rml::Vector<UiPriceRow> price_rows;
    Rml::String price_foot;
    Rml::Vector<UiGroup> filter_groups;
    Rml::Vector<UiListing> listings;
    // The listings' table: gem columns, the filters' columns, and how many
    // more filters were searched than have a column ("+2").
    bool gem_level_col = false, gem_quality_col = false;
    Rml::Vector<UiColumn> list_cols;
    Rml::String list_more;
    Rml::Vector<Rml::String> debug_lines;
    // Map check
    Rml::String verdict, verdict_kind;  // kind: deadly | warning | clean
    Rml::Vector<UiMapStat> map_stats;
    Rml::Vector<UiMapMod> map_mods;
    int profile = 1;
    // Map-like items switch between the map check and the price
    bool can_switch = false;
    Rml::String map_price, map_price_label;  // poe.ninja, in the map check
    // Settings page (s_*)
    int s_tab = 0;
    Rml::Vector<Rml::String> s_tabs, s_profiles;
    Rml::String s_version;
    Rml::Vector<UiHotkey> s_hotkeys;
    int s_warning = -1;  // the hotkey row with the "reaches the game" warning
    Rml::String s_warning_title, s_warning_text, s_warning_key;
    Rml::Vector<UiLeague> s_leagues;
    Rml::String s_league_pinned, s_status, s_min, s_scale;
    bool s_scale_env = false;
    bool s_stash_scroll = true;
    bool s_desktop_cursor = false;
    bool s_auto_watch = true;
    bool s_gpu_tracking = true;
    bool s_heist_watch = true;
    bool s_displays = true;  // the item displays settings (PoE1's vaults and Heist)
    bool s_startup_notice = true;
    bool s_copy_check = false;
    bool s_compact_graph = false;
    bool s_scaled = false;  // the output's scale isn't 1: Wine's cursor grows over the panels
    int s_profile = 1;
    bool s_reset_armed = false;
    Rml::Vector<UiEffect> s_effects;
    int s_threads = 3;
    Rml::String s_profile_name;  // the active profile's: "II"
    bool s_atlas = true;  // the atlas numbers (PoE1's maps)
    Rml::Vector<UiAbout> s_about;
    Rml::String s_note;
    bool s_note_error = false;
    // Map roller (r_*)
    int r_profile = 1;
    Rml::Vector<UiWant> r_wants;
    // The status line: deadly mods hidden, and the longer search's length
    // once it nears the game's limit ("" before that).
    Rml::String r_deadly, r_length, r_broad, r_note, r_hint;
    Rml::String r_last;  // safe | ready: the search the hotkey repeats
    bool r_over = false, r_note_error = false, r_pending = false;
    // Start-up notice
    Rml::String t_state, t_hint, t_warn;
    bool t_busy = false;
};

Rml::String format(const char* fmt, double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), fmt, v);
    return buf;
}

// "2184" -> "2,184"
Rml::String thousands(const std::string& digits) {
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) return digits;
    std::string out;
    int n = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it, ++n) {
        if (n && n % 3 == 0) out.insert(out.begin(), ',');
        out.insert(out.begin(), *it);
    }
    return out;
}

// "3.3", "93", "29,400"
Rml::String amount_text(double v) { return v < 10 ? format("%.1f", v) : thousands(format("%.0f", v)); }

// "0.13", "3.7", "57,536"
Rml::String converted_text(double n) { return n < 1 ? format("%.2f", n) : amount_text(n); }

// In the game's small unit: "93c", PoE2's "93ex".
Rml::String chaos_text(double chaos) { return amount_text(chaos) + small_unit_suffix(); }

// A currency's short name, for a rate whose icon hasn't come in: "div", "ex".
Rml::String currency_short(const std::string& id) {
    if (id == "divine") return "div";
    if (id == small_unit_id()) return small_unit_suffix();
    return id;
}

// A poe.ninja price row in `unit` (a currency id) rather than as priced,
// converted from its worth in the small unit by `rates` ("≈ 4.8 [chaos]");
// as priced if the rate is unknown. The trade estimate isn't converted:
// its currency is the listings'.
void reprice_row(UiPriceRow& r, const std::string& unit, const std::vector<PriceReply::Rate>& rates) {
    r.priced = r.shown;
    if (r.trade || r.worth <= 0 || unit.empty() || unit == r.shown) return;
    double each = unit == small_unit_id() ? 1 : 0;
    for (const PriceReply::Rate& rate : rates)
        if (rate.currency == unit && rate.unit == small_unit_id()) each = rate.amount;
    // Too little to read in it ("≈ 0.00 div"): as priced.
    double n = each > 0 ? r.worth / each : 0;
    if (n < 0.005) return;
    Rml::String amount = "\u2248 " + converted_text(n);
    r.icon = icons_get(unit.c_str()) ? unit : "";
    r.main = r.icon.empty() ? amount + " " + currency_short(unit) : amount;
    r.sub = unit == small_unit_id() ? "" : chaos_text(r.worth);
    r.shown = unit;
}

// A price's worth (in the small unit) in the main currencies, for its hover:
// not in the one it's `shown` in, nor the small unit if that's beside it
// already (`sub`), nor where there's too little to read ("0.00 div").
Rml::Vector<UiRate> other_values(double worth, const Rml::String& shown, const Rml::String& sub,
                                 const std::vector<PriceReply::Rate>& rates, bool mirror) {
    Rml::Vector<UiRate> out;
    auto add = [&](const std::string& id, double each) {
        if (id == shown || each <= 0 || worth / each < 0.005) return;
        UiRate v;
        v.amount = converted_text(worth / each);
        v.unit_name = currency_short(id);
        if (icons_get(id.c_str())) v.unit_icon = id;
        out.push_back(v);
    };
    if (sub.empty()) add(small_unit_id(), 1);
    for (const char* id : {"chaos", "divine", "mirror"}) {
        if (id == std::string(small_unit_id()) || (id == std::string("mirror") && !mirror)) continue;
        double divine = 0;
        for (const PriceReply::Rate& r : rates)
            if (r.currency == "divine" && r.unit == small_unit_id()) divine = r.amount;
        // A mirror's rate is in divines.
        for (const PriceReply::Rate& r : rates)
            if (r.currency == id) add(id, r.unit == small_unit_id() ? r.amount : r.unit == "divine" ? r.amount * divine : 0);
    }
    return out;
}

// What a choice of the listings' currency keeps to: "Only exalted and divine".
Rml::String currency_label(const std::string& c) {
    Rml::String small = small_unit_id();
    if (c == "orbs") return "Only " + small + " and divine";
    if (c == "small") return "Only " + small;
    if (c == "divine") return "Only divine";
    if (c == "chaos") return "Only chaos";
    return "Any currency";
}

// The icons the "Price" header shows for a choice of the listings' currency.
std::vector<const char*> currency_icon_ids(const std::string& c) {
    if (c == "orbs") return {small_unit_id(), "divine"};
    if (c == "small") return {small_unit_id()};
    if (c == "divine") return {"divine"};
    if (c == "chaos") return {"chaos"};
    return {};
}

// "stack of 28" -> "Stack of 28"
Rml::String capitalized(Rml::String s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 'a' + 'A');
    return s;
}

Rml::String joined(const std::vector<Rml::String>& parts) {
    Rml::String out;
    for (const Rml::String& p : parts)
        if (!p.empty()) out += (out.empty() ? "" : " \u00b7 ") + p;
    return out;
}

// A price's week for its row: the days, a readout for each ("3 days ago ·
// 91.8 div", priced from today's price and the day's change against the
// week's start), the change, and the low and high. Nothing with fewer than
// three days: too few to draw. Prices in the row's own currency.
void fill_week(UiPriceRow& r, const PriceLine& p) {
    int known = 0;
    for (const std::optional<double>& d : p.week) known += d.has_value();
    double start = 1 + p.week_change / 100;  // today's price against the week's start
    if (known < 3 || start <= 0) return;
    bool divine = in_divines(p);
    double now = divine ? p.divine : p.chaos;
    Rml::String unit = divine ? " div" : small_unit_suffix();
    double lo = 0, hi = 0;
    bool first = true;
    size_t n = p.week.size();
    for (size_t i = 0; i < n; i++) {
        size_t ago = n - 1 - i;
        Rml::String day = ago == 0 ? "today" : ago == 1 ? "yesterday" : std::to_string(ago) + " days ago";
        if (i > 0) r.week += ",", r.week_labels += "|";
        if (!p.week[i]) {
            r.week_labels += day + " \u00b7 no listings";
            continue;
        }
        double v = now * (1 + *p.week[i] / 100) / start;
        lo = first ? v : std::min(lo, v), hi = first ? v : std::max(hi, v);
        first = false;
        r.week += format("%.2f", *p.week[i]);
        r.week_labels += day + " \u00b7 " + amount_text(v) + unit;
    }
    r.week_up = p.week_change >= 0;
    r.week_change = (r.week_up ? "\u25b2 " : "\u25bc ") + format("%.0f", std::fabs(p.week_change)) + "%";
    r.week_days = known < 7 ? std::to_string(known) + " of 7 days" : "7 days";
    r.week_dashed = known < 7 || p.confidence == "low";
    r.week_foot = "low " + amount_text(lo) + " \u00b7 high " + amount_text(hi) + unit;
}

// Where the weeks go: one item priced (a single row, or a currency's each
// and its stack, which share theirs) gets the large graph under its last
// row, unless the setting asks for small ones; several get a small graph
// each, its change in the row's line. `n`: the poe.ninja rows, first.
void place_weeks(Rml::Vector<UiPriceRow>& rows, size_t n, bool compact) {
    bool one = n == 1 || (n == 2 && rows[1].label.rfind("Stack of", 0) == 0);
    if (one && !compact) {
        rows[n - 1].week_big = !rows[n - 1].week.empty();
        return;
    }
    for (size_t i = 0; i < n; i++) {
        UiPriceRow& r = rows[i];
        if (r.week.empty()) continue;
        r.week_mini = true;
        r.week_after = joined({" 7d", r.week_days == "7 days" ? "" : r.week_days, r.meta});
    }
}

// A poe.ninja price: chaos, or divines (and their worth in chaos) from one up.
UiPriceRow ninja_row(const PriceLine& p) {
    UiPriceRow r;
    r.label = p.label.empty() ? "poe.ninja" : capitalized(p.label);
    bool divine = in_divines(p);
    Rml::String amount = amount_text(divine ? p.divine : p.chaos);
    const char* id = price_icon(p);
    if (icons_get(id)) {
        r.main = amount;
        r.icon = id;
    } else {
        r.main = amount + (divine ? " div" : small_unit_suffix());
    }
    if (divine) r.sub = chaos_text(p.chaos);
    r.worth = p.chaos, r.shown = divine ? "divine" : small_unit_id();
    // Graded as poe.ninja grades it, worded as its own warning is.
    if (p.confidence == "low") {
        r.conf = "low";
        r.conf_head = "Low confidence.";
        r.conf_tip = "poe.ninja's price is based on very few listings, so it may be far off.";
    } else if (p.confidence == "medium") {
        r.conf = "medium";
        r.conf_head = "Medium confidence.";
        r.conf_tip = "poe.ninja's price is based on a relatively low number of listings.";
    }
    fill_week(r, p);
    r.history_ref = p.history_ref;
    return r;
}

// The large graph from the price's whole history (PriceCheck::history)
// instead of its week: the last `days` days of it, priced in the row's own
// currency, each day's readout with its listings. `quantity`: how many the
// row prices (a stack's), the history being one's.
void fill_history(UiPriceRow& r, const PriceLine& p, const PriceHistory& h, size_t days, bool league,
                  double quantity) {
    size_t n = std::min(days, h.values.size()), from = h.values.size() - n;
    bool divine = in_divines(p);
    // Shown units per small unit, times the stack.
    double per = (divine && p.chaos > 0 ? p.divine / p.chaos : 1.0) * quantity;
    Rml::String unit = divine ? " div" : small_unit_suffix();
    Rml::String points, labels;
    std::optional<double> first, last, lo, hi;
    int known = 0;
    for (size_t i = from; i < h.values.size(); i++) {
        size_t ago = h.values.size() - 1 - i;
        Rml::String day = ago == 0 ? "today" : ago == 1 ? "yesterday" : std::to_string(ago) + " days ago";
        if (i > from) points += ",", labels += "|";
        if (!h.values[i]) {
            labels += day + " \u00b7 no listings";
            continue;
        }
        double v = *h.values[i] * per;
        points += format("%.4f", v);
        labels += day + " \u00b7 " + amount_text(v) + unit;
        if (i < h.counts.size() && h.counts[i]) labels += " \u00b7 " + thousands(format("%.0f", *h.counts[i])) + " listed";
        if (!first) first = v;
        last = v;
        known++;
        lo = lo ? std::min(*lo, v) : v;
        hi = hi ? std::max(*hi, v) : v;
    }
    if (known < 2 || *first <= 0) return;
    double change = (*last / *first - 1) * 100;
    r.week = points;
    r.week_labels = labels;
    r.week_up = change >= 0;
    r.week_change = (r.week_up ? "\u25b2 " : "\u25bc ") + format("%.0f", std::fabs(change)) + "%";
    r.week_foot = "low " + amount_text(*lo) + " \u00b7 high " + amount_text(*hi) + unit;
    r.week_dashed = p.confidence == "low";
    r.week_days = league ? "League \u00b7 " + std::to_string(n) + " days" : std::to_string(n) + " days";
}

// The large graph's range: the week unless another was clicked to, and
// whether a click has more to show (a history not fetched yet might).
void range_weeks(Rml::Vector<UiPriceRow>& rows, const std::vector<PriceLine>& prices, const PriceCheck& pc) {
    for (size_t i = 0; i < rows.size() && i < prices.size(); i++) {
        UiPriceRow& r = rows[i];
        if (!r.week_big || r.history_ref.empty()) continue;
        const PriceHistory* h = pc.history(r.history_ref);
        r.week_cycles = !h || PriceCheck::week_ranges(h->values.size()).size() > 1;
        r.week_loading = !h && pc.history_loading();
        if (r.week_loading) r.week_days = "loading\u2026";
        // A currency's stack: as many as it is times "each" (the row above).
        double quantity = 1;
        if (i > 0 && r.label.rfind("Stack of", 0) == 0 && prices[0].chaos > 0) quantity = prices[i].chaos / prices[0].chaos;
        int range = pc.week_range();
        if (h && range == 1) fill_history(r, prices[i], *h, 30, false, quantity);
        if (h && range == 2) fill_history(r, prices[i], *h, h->values.size(), true, quantity);
    }
}

int count_listings(const PriceReply& reply) {
    int n = 0;
    for (const TradeListing& l : reply.listings) n += l.count;
    return n;
}

Rml::String rarity_class(const std::string& rarity) {
    if (rarity == "Divination Card") return "card";
    Rml::String r = rarity;
    std::transform(r.begin(), r.end(), r.begin(), ::tolower);
    return r;
}

time_t mtime(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
}

}  // namespace

struct OverlayUi::Impl {
    System system;
    Files files;
    Rml::Context* context = nullptr;
    // The display labels have a context of their own, drawn on its own, so
    // the GPU's tracking can move them (and only them).
    Rml::Context* scan_context = nullptr;
    RmlRenderer* renderer = nullptr;
    std::map<std::string, Rml::ElementDocument*> docs;
    Model model;
    Rml::DataModelHandle handle;
    PriceCheck* price_check = nullptr;  // during update(), for event callbacks
    uint64_t revision = UINT64_MAX;
    bool range_max_handle = false;  // which handle the current slider drag moves

    void range_input(int index, Rml::Event& ev, bool press) {
        if (!price_check || !price_check->reply()) return;
        const TradeFilter* filter = nullptr;
        for (const TradeFilter& f : price_check->reply()->filters)
            if (f.index == index) filter = &f;
        if (!filter || filter->hi <= filter->lo) return;
        // An unticked row's strip only shows the range: pressing it ticks
        // the row, like clicking its text.
        if (!filter->enabled) {
            if (press) price_check->toggle_filter(index);
            return;
        }
        Rml::Element* track = ev.GetCurrentElement();
        float left = track->GetAbsoluteOffset(Rml::BoxArea::Content).x;
        float width = track->GetBox().GetSize(Rml::BoxArea::Content).x;
        if (width <= 0) return;
        float x = ev.GetParameter<float>("mouse_x", left);
        double lo = filter->lo, hi = filter->hi, step = filter->step > 0 ? filter->step : 1;
        double v = lo + std::clamp((x - left) / width, 0.0f, 1.0f) * (hi - lo);
        v = std::clamp(std::round(v / step) * step, lo, hi);
        double min = filter->min.empty() ? lo : atof(filter->min.c_str());
        double max = filter->max.empty() ? -1 : atof(filter->max.c_str());
        double max_at = max < 0 ? hi : max;
        if (press) {
            double to_min = std::abs(v - std::min(min, hi)), to_max = std::abs(v - max_at);
            range_max_handle = to_max < to_min || (to_max == to_min && v > max_at - 1e-9 && v >= min);
        }
        if (range_max_handle)
            max = v >= hi ? -1 : std::max(v, std::min(min, hi));
        else
            min = std::min(v, max_at);
        price_check->set_bounds(index, min, max);
    }
    // field 0 steps the minimum, 1 the maximum. As on the slider, a maximum
    // at the top of the range is none.
    void bounds_scroll(int index, int field, float delta) {
        if (!price_check || !price_check->reply() || delta == 0) return;
        for (const TradeFilter& f : price_check->reply()->filters) {
            if (f.index != index || f.hi <= f.lo || f.min.empty()) continue;
            double step = f.step > 0 ? f.step : 1;
            double by = delta < 0 ? step : -step;
            double min = atof(f.min.c_str());
            double max = f.max.empty() ? -1 : atof(f.max.c_str());
            if (field == 1) {
                max = std::clamp((max < 0 ? f.hi : max) + by, std::min(min, f.hi), f.hi);
                if (max >= f.hi) max = -1;
            } else {
                min = std::clamp(min + by, f.lo, max < 0 ? f.hi : max);
            }
            price_check->set_bounds(index, min, max);
        }
    }
    uint64_t placed_check = 0;
    bool debug = getenv("POE_WAYTRADE_DEBUG") != nullptr;
    double toast_started = -1;  // elapsed seconds; < 0: not yet
    double toast_fade_at = 0;   // when it starts fading out
    std::string toast_state;    // the daemon state it last showed
    bool toast_off =
        getenv("POE_WAYTRADE_DEMO_ITEM") || getenv("POE_WAYTRADE_DEMO_SETTINGS") || getenv("POE_WAYTRADE_DEMO_ROLLER");
    void update_toast(PriceCheck& pc, VkExtent2D extent);
    // The display scan's labels: one element each, above its tooltip.
    void update_scan_labels(const ScreenScan& scan, VkExtent2D extent);
    std::vector<std::string> scan_rml;  // each label element's content, as set
    // The Runeshape panel's price tags: one element each, beside its row.
    void update_rune_labels(const PriceCheck& pc, VkExtent2D extent);
    std::vector<std::string> rune_rml;
    float ui_scale = 1.0f;     // POE_WAYTRADE_UI_SCALE, else the setting
    bool ui_scale_env = false;
    void sync_settings(PriceCheck& pc, Model& m);
    void sync_roller(PriceCheck& pc, Model& m);
    int frame = 0;
    time_t loaded_mtime = 0;
    bool ok = false;

    bool init(RmlRenderer* renderer);
    void bind_model();
    void load_documents();
    time_t dev_files_mtime() const;
    void sync(PriceCheck& pc);
    void sync_debug(WaylandInput* input, VkExtent2D extent);
    void place(PriceCheck& pc, VkExtent2D extent);
    bool keep_on_screen(const char* path, VkExtent2D extent);
    void mark_cut_mods();
    void sync_map(const PriceReply& reply, uint64_t check_id, Model& m);
    void fill_preview(const TradeListing& l, UiListing& u);
    void place_sockets(const Rml::String& text, UiListing& u);
    // Map mod display order, fixed when a check opens so rows don't jump
    // around while you mark them.
    uint64_t map_order_check = 0;
    int map_order_profile = 0;
    std::vector<int> map_order;
    // The panel document for the current check.
    // The pointer is over a filter's value (a .bound) in a panel.
    bool over_bound() const {
        for (Rml::Element* e = context->GetHoverElement(); e; e = e->GetParentNode())
            if (e->IsClassSet("bound")) return true;
        return false;
    }
    const char* panel_doc(const PriceCheck& pc) const {
        return pc.purpose() == PriceCheck::Purpose::Map ? kMapDoc : kPriceDoc;
    }
    const char* shown_panel = kPriceDoc;
};

OverlayUi::OverlayUi(RmlRenderer* renderer) : impl_(std::make_unique<Impl>()) {
    impl_->ok = impl_->init(renderer);
}

OverlayUi::~OverlayUi() {
    if (impl_->ok) Rml::Shutdown();
}

bool OverlayUi::ok() const { return impl_->ok; }

bool OverlayUi::Impl::init(RmlRenderer* renderer) {
    if (const char* s = getenv("POE_WAYTRADE_UI_SCALE")) ui_scale = std::max(0.25f, (float)atof(s)), ui_scale_env = true;
    this->renderer = renderer;
    Rml::SetRenderInterface(renderer);
    Rml::SetSystemInterface(&system);
    Rml::SetFileInterface(&files);
    if (!Rml::Initialise()) return false;
    register_sparkline();

    const struct {
        const char* path;
        const char* family;
        Rml::Style::FontWeight weight;
    } fonts[] = {
        {"fonts/Inter-Regular.ttf", "Inter", Rml::Style::FontWeight::Normal},
        {"fonts/Inter-Medium.ttf", "Inter", Rml::Style::FontWeight(500)},
        {"fonts/Cinzel.ttf", "Cinzel", Rml::Style::FontWeight::Normal},
    };
    for (auto& f : fonts) {
        for (size_t i = 0; i < embedded_file_count; i++) {
            if (strcmp(embedded_files[i].path, f.path) != 0) continue;
            Rml::LoadFontFace({(const Rml::byte*)embedded_files[i].data, embedded_files[i].size}, f.family,
                              Rml::Style::FontStyle::Normal, f.weight, false);
        }
    }

    // The panels' settings button.
    for (size_t i = 0; i < embedded_file_count; i++)
        if (strcmp(embedded_files[i].path, "ui/gear.png") == 0)
            icons_put("gear", std::string((const char*)embedded_files[i].data, embedded_files[i].size));

    context = Rml::CreateContext("overlay", Rml::Vector2i(1920, 1080));
    scan_context = Rml::CreateContext("labels", Rml::Vector2i(1920, 1080));
    if (!context || !scan_context) return false;
    bind_model();
    load_documents();
    return !docs.empty();
}

void OverlayUi::Impl::bind_model() {
    Rml::DataModelConstructor c = context->CreateDataModel("ui");
    if (auto h = c.RegisterStruct<UiRate>()) {
        h.RegisterMember("amount", &UiRate::amount);
        h.RegisterMember("icon", &UiRate::icon);
        h.RegisterMember("name", &UiRate::name);
        h.RegisterMember("unit_icon", &UiRate::unit_icon);
        h.RegisterMember("unit_name", &UiRate::unit_name);
    }
    c.RegisterArray<Rml::Vector<UiRate>>();
    if (auto h = c.RegisterStruct<UiPriceRow>()) {
        h.RegisterMember("values", &UiPriceRow::values);
        h.RegisterMember("label", &UiPriceRow::label);
        h.RegisterMember("main", &UiPriceRow::main);
        h.RegisterMember("icon", &UiPriceRow::icon);
        h.RegisterMember("sub", &UiPriceRow::sub);
        h.RegisterMember("note", &UiPriceRow::note);
        h.RegisterMember("meta", &UiPriceRow::meta);
        h.RegisterMember("conf", &UiPriceRow::conf);
        h.RegisterMember("conf_head", &UiPriceRow::conf_head);
        h.RegisterMember("conf_tip", &UiPriceRow::conf_tip);
        h.RegisterMember("trade", &UiPriceRow::trade);
        h.RegisterMember("priced", &UiPriceRow::priced);
        h.RegisterMember("answer", &UiPriceRow::answer);
        h.RegisterMember("rule", &UiPriceRow::rule);
        h.RegisterMember("stale", &UiPriceRow::stale);
        h.RegisterMember("pick", &UiPriceRow::pick);
        h.RegisterMember("week", &UiPriceRow::week);
        h.RegisterMember("week_labels", &UiPriceRow::week_labels);
        h.RegisterMember("week_change", &UiPriceRow::week_change);
        h.RegisterMember("week_days", &UiPriceRow::week_days);
        h.RegisterMember("week_foot", &UiPriceRow::week_foot);
        h.RegisterMember("week_after", &UiPriceRow::week_after);
        h.RegisterMember("week_up", &UiPriceRow::week_up);
        h.RegisterMember("week_dashed", &UiPriceRow::week_dashed);
        h.RegisterMember("week_mini", &UiPriceRow::week_mini);
        h.RegisterMember("week_big", &UiPriceRow::week_big);
        h.RegisterMember("history_ref", &UiPriceRow::history_ref);
        h.RegisterMember("week_cycles", &UiPriceRow::week_cycles);
        h.RegisterMember("week_loading", &UiPriceRow::week_loading);
    }
    if (auto h = c.RegisterStruct<UiFilter>()) {
        h.RegisterMember("index", &UiFilter::index);
        h.RegisterMember("enabled", &UiFilter::enabled);
        h.RegisterMember("label", &UiFilter::label);
        h.RegisterMember("min", &UiFilter::min);
        h.RegisterMember("bounds", &UiFilter::bounds);
        h.RegisterMember("split", &UiFilter::split);
        h.RegisterMember("lo", &UiFilter::lo);
        h.RegisterMember("hi", &UiFilter::hi);
        h.RegisterMember("hi_empty", &UiFilter::hi_empty);
        h.RegisterMember("edit_field", &UiFilter::edit_field);
        h.RegisterMember("min_pct", &UiFilter::min_pct);
        h.RegisterMember("roll_pct", &UiFilter::roll_pct);
        h.RegisterMember("max_pct", &UiFilter::max_pct);
        h.RegisterMember("has_slider", &UiFilter::has_slider);
        h.RegisterMember("has_max", &UiFilter::has_max);
        h.RegisterMember("max_roll", &UiFilter::max_roll);
        h.RegisterMember("tier", &UiFilter::tier);
        h.RegisterMember("increased", &UiFilter::increased);
        h.RegisterMember("section", &UiFilter::section);
    }
    if (auto h = c.RegisterStruct<UiPreviewLine>()) {
        h.RegisterMember("kind", &UiPreviewLine::kind);
        h.RegisterMember("text", &UiPreviewLine::text);
        h.RegisterMember("tier", &UiPreviewLine::tier);
    }
    c.RegisterArray<Rml::Vector<UiPreviewLine>>();
    if (auto h = c.RegisterStruct<UiSprite>()) {
        h.RegisterMember("x", &UiSprite::x);
        h.RegisterMember("y", &UiSprite::y);
        h.RegisterMember("w", &UiSprite::w);
        h.RegisterMember("h", &UiSprite::h);
        h.RegisterMember("rect", &UiSprite::rect);
    }
    c.RegisterArray<Rml::Vector<UiSprite>>();
    c.RegisterArray<Rml::Vector<Rml::String>>();
    if (auto h = c.RegisterStruct<UiListing>()) {
        h.RegisterMember("sockets", &UiListing::sockets);
        h.RegisterMember("has_preview", &UiListing::has_preview);
        h.RegisterMember("rarity", &UiListing::rarity);
        h.RegisterMember("name", &UiListing::name);
        h.RegisterMember("base", &UiListing::base);
        h.RegisterMember("meta", &UiListing::meta);
        h.RegisterMember("more", &UiListing::more);
        h.RegisterMember("item_icon", &UiListing::item_icon);
        h.RegisterMember("icon_w", &UiListing::icon_w);
        h.RegisterMember("icon_h", &UiListing::icon_h);
        h.RegisterMember("lines", &UiListing::lines);
        h.RegisterMember("price", &UiListing::price);
        h.RegisterMember("values", &UiListing::values);
        h.RegisterMember("sub", &UiListing::sub);
        h.RegisterMember("age", &UiListing::age);
        h.RegisterMember("count", &UiListing::count);
        h.RegisterMember("icon", &UiListing::icon);
        h.RegisterMember("gem_level", &UiListing::gem_level);
        h.RegisterMember("gem_quality", &UiListing::gem_quality);
        h.RegisterMember("cols", &UiListing::cols);
        h.RegisterMember("old", &UiListing::old);
    }
    if (auto h = c.RegisterStruct<UiColumn>()) {
        h.RegisterMember("name", &UiColumn::name);
        h.RegisterMember("full", &UiColumn::full);
    }
    c.RegisterArray<Rml::Vector<UiColumn>>();
    c.RegisterArray<Rml::Vector<UiPriceRow>>();
    c.RegisterArray<Rml::Vector<UiFilter>>();
    if (auto h = c.RegisterStruct<UiGroup>()) {
        h.RegisterMember("label", &UiGroup::label);
        h.RegisterMember("filters", &UiGroup::filters);
    }
    c.RegisterArray<Rml::Vector<UiGroup>>();
    c.RegisterArray<Rml::Vector<UiListing>>();
    if (auto h = c.RegisterStruct<UiEffect>()) {
        h.RegisterMember("index", &UiEffect::index);
        h.RegisterMember("label", &UiEffect::label);
        h.RegisterMember("value", &UiEffect::value);
        h.RegisterMember("editing", &UiEffect::editing);
    }
    c.RegisterArray<Rml::Vector<UiEffect>>();
    if (auto h = c.RegisterStruct<UiWant>()) {
        h.RegisterMember("index", &UiWant::index);
        h.RegisterMember("label", &UiWant::label);
        h.RegisterMember("value", &UiWant::value);
        h.RegisterMember("hint", &UiWant::hint);
        h.RegisterMember("on", &UiWant::on);
        h.RegisterMember("editing", &UiWant::editing);
    }
    c.RegisterArray<Rml::Vector<UiWant>>();
    if (auto h = c.RegisterStruct<UiMapStat>()) {
        h.RegisterMember("label", &UiMapStat::label);
        h.RegisterMember("value", &UiMapStat::value);
    }
    if (auto h = c.RegisterStruct<UiMapMod>()) {
        h.RegisterMember("index", &UiMapMod::index);
        h.RegisterMember("text", &UiMapMod::text);
        h.RegisterMember("mark", &UiMapMod::mark);
        h.RegisterMember("tag", &UiMapMod::tag);
    }
    c.RegisterArray<Rml::Vector<UiMapStat>>();
    c.RegisterArray<Rml::Vector<UiMapMod>>();
    if (auto h = c.RegisterStruct<UiHotkey>()) {
        h.RegisterMember("index", &UiHotkey::index);
        h.RegisterMember("label", &UiHotkey::label);
        h.RegisterMember("desc", &UiHotkey::desc);
        h.RegisterMember("key", &UiHotkey::key);
        h.RegisterMember("old", &UiHotkey::old);
        h.RegisterMember("state", &UiHotkey::state);
        h.RegisterMember("can_clear", &UiHotkey::can_clear);
    }
    c.RegisterArray<Rml::Vector<UiHotkey>>();
    if (auto h = c.RegisterStruct<UiAbout>()) {
        h.RegisterMember("label", &UiAbout::label);
        h.RegisterMember("value", &UiAbout::value);
    }
    c.RegisterArray<Rml::Vector<UiAbout>>();
    if (auto h = c.RegisterStruct<UiLeague>()) {
        h.RegisterMember("value", &UiLeague::value);
        h.RegisterMember("label", &UiLeague::label);
        h.RegisterMember("now", &UiLeague::now);
        h.RegisterMember("on", &UiLeague::on);
    }
    c.RegisterArray<Rml::Vector<UiLeague>>();

    c.Bind("name", &model.name);
    c.Bind("base", &model.base);
    c.Bind("subtitle", &model.subtitle);
    c.Bind("rarity", &model.rarity);
    c.Bind("state", &model.state);
    c.Bind("status", &model.status);
    c.Bind("status_error", &model.status_error);
    c.Bind("total", &model.total);
    c.Bind("hint", &model.hint);
    c.Bind("closable", &model.closable);
    c.Bind("base_label", &model.base_label);
    c.Bind("has_base", &model.has_base);
    c.Bind("base_preset", &model.base_preset);
    c.Bind("preset_base", &model.preset_base);
    c.Bind("corrupted_on", &model.corrupted_on);
    c.Bind("six_link_offered", &model.six_link_offered);
    c.Bind("six_link_on", &model.six_link_on);
    c.Bind("unid_offered", &model.unid_offered);
    c.Bind("unid_on", &model.unid_on);
    c.Bind("corrupted_label", &model.corrupted_label);
    c.Bind("corrupted_kind", &model.corrupted_kind);
    c.Bind("base_only", &model.base_only);
    c.Bind("searched", &model.searched);
    c.Bind("stale", &model.stale);
    c.Bind("verdict", &model.verdict);
    c.Bind("verdict_kind", &model.verdict_kind);
    c.Bind("map_stats", &model.map_stats);
    c.Bind("map_mods", &model.map_mods);
    c.Bind("profile", &model.profile);
    c.Bind("searching", &model.searching);
    c.Bind("price_rows", &model.price_rows);
    c.Bind("price_foot", &model.price_foot);
    c.Bind("filter_groups", &model.filter_groups);
    c.Bind("listings", &model.listings);
    c.Bind("gem_level_col", &model.gem_level_col);
    c.Bind("gem_quality_col", &model.gem_quality_col);
    c.Bind("list_cols", &model.list_cols);
    c.Bind("list_more", &model.list_more);
    c.Bind("currency", &model.currency);
    c.Bind("currency_tip", &model.currency_tip);
    c.Bind("currency_icons", &model.currency_icons);
    c.Bind("rates", &model.rates);
    c.Bind("rates_row", &model.rates_row);
    c.Bind("debug_lines", &model.debug_lines);
    c.Bind("can_switch", &model.can_switch);
    c.Bind("map_price", &model.map_price);
    c.Bind("map_price_label", &model.map_price_label);
    c.Bind("s_tab", &model.s_tab);
    c.Bind("s_tabs", &model.s_tabs);
    c.Bind("s_profiles", &model.s_profiles);
    c.Bind("s_version", &model.s_version);
    c.Bind("s_hotkeys", &model.s_hotkeys);
    c.Bind("s_warning", &model.s_warning);
    c.Bind("s_warning_title", &model.s_warning_title);
    c.Bind("s_warning_text", &model.s_warning_text);
    c.Bind("s_warning_key", &model.s_warning_key);
    c.Bind("s_leagues", &model.s_leagues);
    c.Bind("s_league_pinned", &model.s_league_pinned);
    c.Bind("s_status", &model.s_status);
    c.Bind("s_min", &model.s_min);
    c.Bind("s_scale", &model.s_scale);
    c.Bind("s_scale_env", &model.s_scale_env);
    c.Bind("s_stash_scroll", &model.s_stash_scroll);
    c.Bind("s_desktop_cursor", &model.s_desktop_cursor);
    c.Bind("s_auto_watch", &model.s_auto_watch);
    c.Bind("s_gpu_tracking", &model.s_gpu_tracking);
    c.Bind("s_heist_watch", &model.s_heist_watch);
    c.Bind("s_displays", &model.s_displays);
    c.Bind("s_startup_notice", &model.s_startup_notice);
    c.Bind("s_copy_check", &model.s_copy_check);
    c.Bind("s_compact_graph", &model.s_compact_graph);
    c.Bind("s_scaled", &model.s_scaled);
    c.Bind("s_profile", &model.s_profile);
    c.Bind("s_reset_armed", &model.s_reset_armed);
    c.Bind("s_effects", &model.s_effects);
    c.Bind("s_threads", &model.s_threads);
    c.Bind("s_profile_name", &model.s_profile_name);
    c.Bind("s_atlas", &model.s_atlas);
    c.Bind("s_about", &model.s_about);
    c.Bind("s_note", &model.s_note);
    c.Bind("s_note_error", &model.s_note_error);
    c.Bind("r_profile", &model.r_profile);
    c.Bind("r_wants", &model.r_wants);
    c.Bind("r_length", &model.r_length);
    c.Bind("r_last", &model.r_last);
    c.Bind("r_deadly", &model.r_deadly);
    c.Bind("r_broad", &model.r_broad);
    c.Bind("r_note", &model.r_note);
    c.Bind("r_hint", &model.r_hint);
    c.Bind("r_over", &model.r_over);
    c.Bind("r_note_error", &model.r_note_error);
    c.Bind("r_pending", &model.r_pending);
    c.Bind("t_state", &model.t_state);
    c.Bind("t_hint", &model.t_hint);
    c.Bind("t_warn", &model.t_warn);
    c.Bind("t_busy", &model.t_busy);

    // Events arrive while update() feeds pointer input, with price_check set.
    c.BindEventCallback("close", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->close();
    });
    c.BindEventCallback("toggle_preset", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->toggle_preset();
    });
    c.BindEventCallback("toggle_base", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check && price_check->reply()) price_check->set_base_only(!price_check->reply()->base_only);
    });
    c.BindEventCallback("toggle_corrupted", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->toggle_corrupted();
    });
    c.BindEventCallback("toggle_six_link", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->toggle_six_link();
    });
    c.BindEventCallback("toggle_unidentified", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->toggle_unidentified();
    });
    // Bound to mousedown: left button cycles forward, right button back.
    c.BindEventCallback("cycle_currency", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList&) {
        int button = ev.GetParameter<int>("button", 0);
        if (price_check && button <= 1) price_check->cycle_currency(button == 1);
    });
    // A click on a poe.ninja price converts it to the next currency it's not
    // priced in. Args: trade, pick, priced. Nothing on the trade estimate;
    // an unidentified unique's candidate leaves the click to its row, which
    // picks it.
    c.BindEventCallback("price_click", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (args.size() < 3 || !price_check || args[0].Get<bool>() || args[1].Get<int>() >= 0) return;
        price_check->cycle_price_unit(args[2].Get<Rml::String>());
        ev.StopPropagation();
    });
    c.BindEventCallback("week_range", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (price_check && !args.empty()) price_check->cycle_week_range(args[0].Get<Rml::String>());
        ev.StopPropagation();
    });
    c.BindEventCallback("pick_unique", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
        int index = args.empty() ? -1 : args[0].Get<int>();
        if (price_check && index >= 0) price_check->pick_unique(index);
    });
    c.BindEventCallback("search", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->search();
    });
    // Range sliders: a press moves the nearer handle there, dragging moves it on.
    c.BindEventCallback("range_press", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (!args.empty()) range_input(args[0].Get<int>(), ev, true);
    });
    c.BindEventCallback("range_drag", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (!args.empty()) range_input(args[0].Get<int>(), ev, false);
    });
    // bounds_scroll(index, field): the wheel over either half of a filter's
    // value moves that bound one step (also where typing isn't available:
    // see edit_bounds below).
    c.BindEventCallback("bounds_scroll", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (args.size() < 2) return;
        bounds_scroll(args[0].Get<int>(), args[1].Get<int>(), ev.GetParameter<float>("wheel_delta_y", 0));
        ev.StopPropagation();
    });
    // edit_bounds(index, field): clicking either half of a filter's value
    // types into it (where the compositor lets us take the keyboard); the
    // click doesn't also toggle the filter.
    c.BindEventCallback("edit_bounds", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        if (price_check && args.size() >= 2 && ev.GetParameter<int>("button", 0) == 0)
            price_check->edit_bounds(args[0].Get<int>(), args[1].Get<int>());
        ev.StopPropagation();
    });
    c.BindEventCallback("toggle_filter", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
        if (price_check && !args.empty()) price_check->toggle_filter(args[0].Get<int>());
    });
    // Bound to mousedown: left button cycles forward, right button back.
    c.BindEventCallback("cycle_mod", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        int button = ev.GetParameter<int>("button", 0);
        if (price_check && !args.empty() && button <= 1) price_check->cycle_mod(args[0].Get<int>(), button == 1);
    });
    c.BindEventCallback("set_profile", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
        if (price_check && !args.empty()) price_check->set_profile(args[0].Get<int>());
    });
    c.BindEventCallback("switch_view", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->switch_view();
    });
    c.BindEventCallback("open_trade", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
        if (price_check) price_check->open_trade();
    });

    // Settings page
    auto settings_event = [this, &c](const char* name, auto fn) {
        c.BindEventCallback(name, [this, fn](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
            if (price_check) fn(price_check->settings(), args);
        });
    };
    using Args = const Rml::VariantList&;
    auto arg = [](Args args) { return args.empty() ? 0 : args[0].Get<int>(); };
    settings_event("open_settings", [this](SettingsPage&, Args) { price_check->open_settings(); });
    settings_event("settings_close", [](SettingsPage& s, Args) { s.close(); });
    settings_event("settings_tab", [arg](SettingsPage& s, Args a) { s.set_tab((SettingsPage::Tab)arg(a)); });
    settings_event("hotkey_capture", [arg](SettingsPage& s, Args a) {
        auto action = (SettingsPage::Action)arg(a);
        s.capturing() == action ? s.cancel_capture() : s.begin_capture(action);
    });
    settings_event("hotkey_clear", [arg](SettingsPage& s, Args a) { s.clear_hotkey((SettingsPage::Action)arg(a)); });
    settings_event("warning_retry", [](SettingsPage& s, Args) { s.warning_retry(); });
    settings_event("warning_accept", [](SettingsPage& s, Args) { s.warning_accept(); });
    settings_event("warning_keep", [](SettingsPage& s, Args) { s.warning_keep(); });
    settings_event("stash_scroll", [arg](SettingsPage& s, Args a) { s.set_stash_scroll(arg(a) != 0); });
    settings_event("desktop_cursor", [arg](SettingsPage& s, Args a) { s.set_desktop_cursor(arg(a) != 0); });
    settings_event("auto_watch", [arg](SettingsPage& s, Args a) { s.set_auto_watch(arg(a) != 0); });
    settings_event("gpu_tracking", [arg](SettingsPage& s, Args a) { s.set_gpu_tracking(arg(a) != 0); });
    settings_event("heist_watch", [arg](SettingsPage& s, Args a) { s.set_heist_watch(arg(a) != 0); });
    settings_event("startup_notice", [arg](SettingsPage& s, Args a) { s.set_startup_notice(arg(a) != 0); });
    settings_event("copy_check", [arg](SettingsPage& s, Args a) { s.set_copy_check(arg(a) != 0); });
    settings_event("compact_graph", [arg](SettingsPage& s, Args a) { s.set_compact_graph(arg(a) != 0); });
    settings_event("league_pick", [](SettingsPage& s, Args a) {
        if (!a.empty()) s.set_league(a[0].Get<Rml::String>());
    });
    settings_event("settings_status", [](SettingsPage& s, Args a) {
        if (!a.empty()) s.set_status(a[0].Get<Rml::String>());
    });
    settings_event("min_step", [arg](SettingsPage& s, Args a) { s.step_min(arg(a)); });
    settings_event("scale_step", [arg](SettingsPage& s, Args a) { s.step_scale(arg(a)); });
    settings_event("settings_profile", [arg](SettingsPage& s, Args a) { s.set_map_profile(arg(a)); });
    settings_event("map_reset", [](SettingsPage& s, Args) { s.reset_map_marks(); });
    settings_event("threads_pick", [arg](SettingsPage& s, Args a) { s.pick_map_threads(arg(a)); });
    settings_event("effect_edit", [arg](SettingsPage& s, Args a) { s.edit_effect(arg(a)); });
    // effect_scroll(field): the wheel steps it by 1 (also where typing isn't
    // available).
    c.BindEventCallback("effect_scroll", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        float delta = ev.GetParameter<float>("wheel_delta_y", 0);
        if (price_check && !args.empty() && delta != 0)
            price_check->settings().step_effect(args[0].Get<int>(), delta < 0 ? 1 : -1);
        ev.StopPropagation();
    });
    settings_event("settings_reset", [](SettingsPage& s, Args) { s.reset_defaults(); });

    // Map roller
    auto roller_event = [this, &c](const char* name, auto fn) {
        c.BindEventCallback(name, [this, fn](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
            if (price_check) fn(price_check->roller(), args);
        });
    };
    roller_event("roller_close", [](MapRoller& r, Args) { r.close(); });
    roller_event("roller_profile", [arg](MapRoller& r, Args a) { r.set_profile(arg(a)); });
    roller_event("roller_toggle", [arg](MapRoller& r, Args a) { r.toggle_want(arg(a)); });
    roller_event("roller_edit", [arg](MapRoller& r, Args a) { r.edit_min(arg(a)); });
    roller_event("roller_step", [](MapRoller& r, Args a) {
        if (a.size() >= 2) r.step_min(a[0].Get<int>(), a[1].Get<int>());
    });
    roller_event("roller_copy", [](MapRoller& r, Args) { r.copy(); });
    roller_event("roller_safe", [](MapRoller& r, Args) { r.submit(MapRoller::Search::Safe); });
    roller_event("roller_ready", [](MapRoller& r, Args) { r.submit(MapRoller::Search::Ready); });
    // roller_scroll(index): the wheel steps a minimum by 1.
    c.BindEventCallback("roller_scroll", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        float delta = ev.GetParameter<float>("wheel_delta_y", 0);
        if (price_check && !args.empty() && delta != 0)
            price_check->roller().step_min(args[0].Get<int>(), delta < 0 ? 1 : -1);
        ev.StopPropagation();
    });
    handle = c.GetModelHandle();
}

void OverlayUi::Impl::load_documents() {
    for (auto& [path, doc] : docs) doc->Close();
    docs.clear();
    scan_rml.clear();
    rune_rml.clear();
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    for (const char* path : kDocuments) {
        Rml::Context* into = path == kScanDoc ? scan_context : context;
        if (auto* doc = into->LoadDocument(path))
            docs[path] = doc;
        else
            poe_log("ui: couldn't load %s", path);
    }
    loaded_mtime = dev_files_mtime();
    revision = UINT64_MAX;  // re-sync visibility
}

time_t OverlayUi::Impl::dev_files_mtime() const {
    if (files.dev_dir.empty()) return 0;
    time_t newest = mtime(files.dev_dir + "/ui/theme.rcss");
    for (const char* path : kDocuments) newest = std::max(newest, mtime(files.dev_dir + "/" + path));
    return newest;
}

void OverlayUi::update(PriceCheck& pc, ScreenScan& scan, WaylandInput* input, VkExtent2D extent) {
    Impl& d = *impl_;
    if (!d.ok) return;
    d.frame++;

    // Live editing: reload documents when their files change.
    if (!d.files.dev_dir.empty() && d.frame % 60 == 0 && d.dev_files_mtime() != d.loaded_mtime) {
        poe_log("ui: reloading documents");
        d.load_documents();
    }

    d.context->SetDimensions(Rml::Vector2i((int)extent.width, (int)extent.height));
    if (!d.ui_scale_env) d.ui_scale = (float)pc.settings().values().ui_scale;
    d.context->SetDensityIndependentPixelRatio((input ? (float)input->scale() : 1.0f) * d.ui_scale);
    d.scan_context->SetDimensions(Rml::Vector2i((int)extent.width, (int)extent.height));
    d.scan_context->SetDensityIndependentPixelRatio(d.context->GetDensityIndependentPixelRatio());
    // Wine draws its cursor for scale 1 over our surface, so at any other
    // scale (fractional or not) it shows at the wrong size there.
    bool scaled = input && std::abs(input->scale() - 1.0) > 0.01;
    if (scaled != d.model.s_scaled) {
        d.model.s_scaled = scaled;
        d.handle.DirtyVariable("s_scaled");
    }

    d.price_check = &pc;
    if (input) {
        for (const PointerEvent& ev : input->take_pointer_events()) {
            switch (ev.type) {
            case PointerEvent::Motion: d.context->ProcessMouseMove((int)ev.x, (int)ev.y, 0); break;
            case PointerEvent::Leave: d.context->ProcessMouseLeave(); break;
            case PointerEvent::Button:
                // Clicking the panel keeps it open (see PriceCheck::lock).
                if (ev.down) pc.lock();
                // A click anywhere but a filter's value (which moves the
                // edit, see edit_bounds) applies what's typed, before the
                // click does what it does (a search with it, say).
                if (ev.down && pc.bounds_edit() && !d.over_bound()) pc.apply_edit();
                ev.down ? d.context->ProcessMouseButtonDown(ev.button, 0)
                        : d.context->ProcessMouseButtonUp(ev.button, 0);
                break;
            case PointerEvent::Wheel: d.context->ProcessMouseWheel(Rml::Vector2f(0, -ev.wheel), 0); break;
            }
        }
    }
    d.price_check = nullptr;

    d.sync(pc);
    if (d.debug && d.frame % 30 == 0) d.sync_debug(input, extent);

    for (const char* path : {kPriceDoc, kMapDoc}) {
        auto it = d.docs.find(path);
        if (it == d.docs.end()) continue;
        bool want = pc.visible() && path == d.panel_doc(pc);
        if (want && !it->second->IsVisible()) it->second->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        if (!want && it->second->IsVisible()) it->second->Hide();
    }
    for (auto [path, want] : {std::pair{kSettingsDoc, pc.settings().visible()}, std::pair{kRollerDoc, pc.roller().visible()}}) {
        auto it = d.docs.find(path);
        if (it == d.docs.end()) continue;
        if (want && !it->second->IsVisible()) it->second->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        if (!want && it->second->IsVisible()) it->second->Hide();
    }
    d.update_toast(pc, extent);
    d.update_scan_labels(scan, extent);
    d.scan_context->Update();
    d.update_rune_labels(pc, extent);
    if (auto it = d.docs.find(kDebugDoc); it != d.docs.end()) {
        if (d.debug && !it->second->IsVisible()) it->second->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    }

    d.place(pc, extent);
    d.context->Update();
    // Keeping the panel on screen needs its laid-out size; redo the layout
    // if that moved it.
    bool moved = d.keep_on_screen(d.shown_panel, extent);
    moved = d.keep_on_screen(kSettingsDoc, extent) || moved;
    if (d.keep_on_screen(kRollerDoc, extent) || moved) d.context->Update();
    d.mark_cut_mods();
    if (input) input->set_cursor(pc.settings().values().desktop_cursor, d.system.cursor);
}

void OverlayUi::render(bool gpu_labels) {
    if (!impl_->ok) return;
    impl_->context->Render();
    impl_->renderer->set_label_mode(gpu_labels);
    impl_->scan_context->Render();
    impl_->renderer->set_label_mode(false);
}

std::vector<std::array<float, 4>> OverlayUi::scan_label_rects() const {
    std::vector<std::array<float, 4>> out;
    auto it = impl_->docs.find(kScanDoc);
    if (!impl_->ok || it == impl_->docs.end() || !it->second->IsVisible()) return out;
    Rml::ElementDocument* doc = it->second;
    for (int i = 0; i < doc->GetNumChildren(); i++) {
        Rml::Element* e = doc->GetChild(i);
        Rml::Vector2f pos = e->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f size = e->GetBox().GetSize(Rml::BoxArea::Border);
        out.push_back({pos.x, pos.y, pos.x + size.x, pos.y + size.y});
    }
    return out;
}

std::vector<InputRect> OverlayUi::input_rects() const {
    std::vector<InputRect> rects;
    if (!impl_->ok) return rects;
    for (auto& [path, doc] : impl_->docs) {
        // The start-up notice and the display labels let clicks through to
        // the game (the labels' document covers the screen).
        if (!doc->IsVisible() || path == kToastDoc || path == kScanDoc || path == kRuneDoc) continue;
        Rml::Vector2f pos = doc->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f size = doc->GetBox().GetSize(Rml::BoxArea::Border);
        rects.push_back({(int)floorf(pos.x), (int)floorf(pos.y), (int)ceilf(size.x), (int)ceilf(size.y)});
    }
    return rects;
}

void OverlayUi::Impl::sync(PriceCheck& pc) {
    if (pc.revision() == revision && pc.searching() == model.searching) return;
    revision = pc.revision();

    Model m;
    m.debug_lines = std::move(model.debug_lines);
    m.s_scaled = model.s_scaled;
    sync_settings(pc, m);
    sync_roller(pc, m);
    const SettingsPage::Values& sv = pc.settings().values();
    // "ready" once prices are in; until then, or without the daemon, only running.
    m.t_busy = pc.daemon_state() != "ready" && !pc.daemon_state().empty();
    if (pc.daemon_state() == "loading") m.t_state = "is running · loading prices";
    else if (pc.daemon_state() == "error") m.t_state = "is running";
    else m.t_state = "is ready";
    m.t_hint = combo_label(sv.hotkeys[(int)SettingsPage::Action::Quick]) + ": price check  ·  " +
               combo_label(sv.hotkeys[(int)SettingsPage::Action::Settings]) + ": settings";
    if (pc.daemon_state() == "error") m.t_warn = pc.daemon_error();
    m.searching = pc.searching();
    bool map = pc.purpose() == PriceCheck::Purpose::Map;
    // Only a locked panel (Ctrl+Alt+D) needs a close button: the
    // others close by themselves when the mouse moves away.
    m.closable = pc.mode() == PriceCheck::Mode::Locked;
    switch (pc.mode()) {
    case PriceCheck::Mode::Quick: {
        // The quick look key's modifiers (Ctrl) keep it open.
        Rml::String hold = mods_label(pc.hold_mods());
        Rml::String start = hold.empty() ? "Move" : "Hold " + hold + " and move";
        m.hint = start + (map ? " here to mark mods" : " here to use filters");
        break;
    }
    // Same line count as in Quick, so pinning doesn't resize the panel
    // (and pull it out from under the pointer).
    case PriceCheck::Mode::Pinned: {
        Rml::String hold = mods_label(pc.hold_mods());
        m.hint = hold.empty() ? "Move away to close" : "Release " + hold + " and move away to close";
        break;
    }
    case PriceCheck::Mode::Locked:
        if (map) m.hint = "Click a mod to mark it · right-click to go back";
        else if (const auto& e = pc.bounds_edit(); e && !pc.keyboard_taken())
            m.hint = "Taking the keyboard from the game…";
        else if (e)
            m.hint = "Type a number · Tab: next · Enter: search · Esc: cancel";
        else if (const auto& r = pc.reply(); r && r->status == "ok" && !r->prices.empty() && !r->prices[0].unique.empty())
            m.hint = "Click a unique to search for it";
        break;
    }
    const auto& item = pc.item();
    const auto& reply = pc.reply();
    m.can_switch = pc.can_switch_view();

    if (item) {
        m.name = item->name;
        m.base = item->base;
        m.rarity = rarity_class(item->rarity);
        // "Rare · Rings", but just "Stackable Currency" / "Skill Gems".
        bool redundant = item->rarity.empty() || item->item_class.find(item->rarity) != std::string::npos;
        m.subtitle = redundant ? item->item_class : item->rarity + " · " + item->item_class;
        if (!item->item_level.empty()) m.subtitle += " · ilvl " + item->item_level;
        // An unidentified unique the daemon recognised by its art.
        // (A unique picked from several that look alike has its own name.)
        if (!pc.art_matched().empty()) {
            if (m.name.empty()) m.name = pc.art_matched();
            m.subtitle += " · matched by art";
        }
    }

    if (!item || !reply) {
        m.state = "status";
        m.status = !pc.status().empty() ? pc.status()
                   : m.searching         ? (map ? (is_poe2() ? "Checking waystone…" : "Checking map…") : "Checking price…")
                                         : (map ? (is_poe2() ? "No waystone check" : "No map check") : "No price");
        m.status_error = !pc.status().empty();
    } else if (reply->status == "map") {
        m.state = "map";
        if (!reply->subtitle.empty()) m.subtitle = reply->subtitle;
        sync_map(*reply, pc.check_id(), m);
        if (!reply->prices.empty()) {
            const PriceLine& p = reply->prices[0];
            m.map_price = p.divine >= 1.0 ? format(p.divine >= 10 ? "%.0f div" : "%.1f div", p.divine) : chaos_text(p.chaos);
            m.map_price_label = p.label;
        }
    } else if (reply->status == "not_map") {
        m.state = "status";
        m.status = is_poe2() ? "Not a waystone. The waystone check is for waystones and logbooks."
                             : "Not a map. The map check is for maps, invitations, contracts and logbooks.";
    } else if (reply->status == "trade") {
        m.state = "trade";
        m.status = pc.status();
        m.total = reply->total;
        m.searched = reply->searched;
        m.stale = pc.stale();
        m.base_only = reply->base_only;
        m.base_label = reply->base_type;
        m.base_preset = reply->base_preset;
        m.preset_base = reply->preset == "base";
        // The base item preset always searches the exact base.
        if (m.preset_base) m.base_only = true;
        m.has_base = !reply->category_label.empty();
        m.corrupted_on = reply->corrupted != "any";
        m.six_link_offered = reply->six_link_offered;
        m.six_link_on = reply->six_link;
        m.unid_offered = reply->unidentified_offered;
        m.unid_on = reply->unidentified;
        m.currency = reply->currency;
        Rml::String next = currency_label(next_currency(reply->currency));
        next[0] = (char)(next[0] - 'A' + 'a');  // mid-sentence
        m.currency_tip = currency_label(reply->currency) + " \u00b7 click for " + next;
        for (const char* id : currency_icon_ids(reply->currency))
            if (icons_get(id)) m.currency_icons.push_back(id);
        m.corrupted_kind = reply->item_corrupted ? "yes" : "no";
        m.corrupted_label = reply->item_corrupted ? "Corrupted" : "Uncorrupted";
        // A unique's poe.ninja price, which doesn't know its rolls, above the
        // trade search's estimate (filled in below).
        for (const PriceLine& p : reply->prices) m.price_rows.push_back(ninja_row(p));
        if (!m.price_rows.empty()) {
            const Rml::String& listed = reply->prices[0].listings;
            UiPriceRow& last = m.price_rows.back();
            last.meta = joined({listed.empty() ? "" : thousands(listed) + " listed",
                                m.price_rows[0].label == "poe.ninja" ? "" : "poe.ninja",
                                item && item->rarity == "Unique" ? "rolls not counted" : ""});
            place_weeks(m.price_rows, m.price_rows.size(), sv.compact_graph);
            range_weeks(m.price_rows, reply->prices, pc);
        }
        // Groups in panel order; the top one takes its name from what's in it.
        auto has = [&](const char* section) {
            return std::any_of(reply->filters.begin(), reply->filters.end(),
                               [&](const TradeFilter& f) { return f.section == section; });
        };
        Rml::String top = m.preset_base ? "Base item" : has("weapon") ? "Weapon" : has("armour") ? "Armour" : has("map") ? (is_poe2() ? "Waystone" : "Map")
                        : has("gem")       ? "Gem"
                                           : "Item";
        m.filter_groups = {{top, {}}, {"Enchant", {}}, {"Implicit", {}}, {"Totals", {}}, {"Mods", {}}};
        for (const TradeFilter& f : reply->filters) {
            UiFilter u{f.index, f.enabled, f.label, f.min};
            u.has_slider = f.draw_slider && f.hi > f.lo && !f.min.empty();
            if (u.has_slider) {
                auto pct = [&](double v) { return (float)std::clamp((v - f.lo) / (f.hi - f.lo) * 100, 0.0, 100.0); };
                u.min_pct = pct(atof(f.min.c_str()));
                u.has_max = !f.max.empty();
                u.max_pct = u.has_max ? pct(atof(f.max.c_str())) : 100;
                if (!f.roll.empty()) u.roll_pct = pct(atof(f.roll.c_str()));
            }
            u.split = !f.min.empty();
            if (u.split) {
                u.lo = f.min;
                u.hi = f.max;
            } else if (!f.max.empty()) {
                u.bounds = "\u2264 " + f.max;
            }
            // Being typed into: what's typed so far, a caret in its half.
            if (const auto& e = pc.bounds_edit(); e && e->index == f.index) {
                u.edit_field = e->field;
                u.lo = e->min + (e->field == 0 ? "|" : "");
                u.hi = e->max + (e->field == 1 ? "|" : "");
            }
            u.hi_empty = u.hi.empty();
            if (u.hi_empty) u.hi = "max";
            u.max_roll = f.max_roll;
            if (f.tier > 0) u.tier = "T" + std::to_string(f.tier);
            if (f.increased > 0) u.increased = "+" + std::to_string(f.increased) + "%";
            u.section = f.section;
            const std::string& sec = f.section;
            size_t group = sec == "enchant"                                         ? 1
                         : sec == "implicit" || sec == "exarch" || sec == "eater"
                                 || sec == "corruption"                           ? 2
                         : sec == "total"                                         ? 3
                         : sec == "mod" || sec == "fractured" || sec == "crafted"
                                 || sec == "veiled"                               ? 4 : 0;
            m.filter_groups[group].filters.push_back(u);
        }
        // Each eldritch implicit's tier row next to its mods: plain, Exarch,
        // Eater, then corruption's, which replaced the base's own.
        auto rank = [](const UiFilter& f) {
            return f.section == "exarch" ? 1 : f.section == "eater" ? 2 : f.section == "corruption" ? 3 : 0;
        };
        std::stable_sort(m.filter_groups[2].filters.begin(), m.filter_groups[2].filters.end(),
                         [&](const UiFilter& a, const UiFilter& b) { return rank(a) < rank(b); });
        m.filter_groups.erase(std::remove_if(m.filter_groups.begin(), m.filter_groups.end(),
                                             [](const UiGroup& g) { return g.filters.empty(); }),
                              m.filter_groups.end());
        // Tab goes through the values in the order they're shown.
        std::vector<int> tab_order;
        for (const UiGroup& g : m.filter_groups)
            for (const UiFilter& f : g.filters)
                if (f.split) tab_order.push_back(f.index);
        pc.set_tab_order(std::move(tab_order));
        // Columns over the listings: a gem's level and quality, and what each
        // listing has of the searched filters, in panel order, three at most.
        // A column the same on every row (a gem level searched exactly, an
        // item level all listings share) says nothing: it's left out.
        auto value_of = [](const TradeListing& l, int index) -> std::string {
            for (const auto& v : l.values)
                if (v.first == index) return v.second;
            return "";
        };
        auto varies = [&](auto&& get) {
            std::set<std::string> seen;
            for (const TradeListing& l : reply->listings) seen.insert(get(l));
            seen.erase("");
            return seen.size() > 1 || (seen.size() == 1 && reply->listings.size() == 1);
        };
        std::vector<int> cols;
        int more = 0;
        for (const UiGroup& g : m.filter_groups)
            for (const UiFilter& f : g.filters) {
                if (f.section == "gem" || !varies([&](const TradeListing& l) { return value_of(l, f.index); })) continue;
                if (cols.size() < 3) cols.push_back(f.index);
                else more++;
            }
        for (int index : cols)
            for (const TradeFilter& f : reply->filters)
                if (f.index == index) m.list_cols.push_back({f.column.empty() ? f.label : f.column, f.label});
        if (more) m.list_more = "+" + std::to_string(more);

        for (const TradeListing& l : reply->listings) {
            UiListing u;
            // The amount and its currency's icon; the name until the icon arrives.
            u.price = l.amount;
            if (icons_get(l.currency_id)) u.icon = l.currency_id;
            else u.price += " " + l.currency;
            // Skip conversions too small to read ("0.0c").
            if (l.chaos >= 0.1 && l.currency != small_unit_name()) u.sub = chaos_text(l.chaos);
            u.worth = l.chaos, u.shown = l.currency_id;
            u.age = l.age;
            if (l.count > 1) u.count = "×" + std::to_string(l.count);
            // A gem's level and quality ("Level 20 · 23%"), each in its column.
            for (const auto& p : l.preview) {
                if (p.kind != "gem") continue;
                const std::string& t = p.text;
                if (size_t at = t.find("Level "); at != std::string::npos)
                    u.gem_level = t.substr(at + 6, t.find_first_not_of("0123456789", at + 6) - (at + 6));
                if (size_t pct = t.find('%'); pct != std::string::npos) {
                    size_t start = t.find_last_not_of("0123456789", pct - 1) + 1;
                    u.gem_quality = t.substr(start, pct + 1 - start);
                }
            }
            for (int index : cols) {
                std::string v = value_of(l, index);
                u.cols.push_back(v.empty() ? "\u2013" : v);
            }
            // Listed a day or more ago (the newest of a group): often sold,
            // or not really for sale.
            int age = atoi(l.age.c_str());
            size_t unit = l.age.find_first_not_of("0123456789");
            char u_unit = unit == std::string::npos ? 0 : l.age[unit];
            u.old = u_unit == 'd' || (u_unit == 'h' && age >= 24);
            fill_preview(l, u);
            m.listings.push_back(u);
        }
        // A gem's level and quality columns, unless they're the same on every row.
        auto gem_varies = [&](Rml::String UiListing::*field) {
            std::set<Rml::String> seen;
            for (const UiListing& u : m.listings)
                if (!(u.*field).empty()) seen.insert(u.*field);
            return seen.size() > 1 || (seen.size() == 1 && m.listings.size() == 1);
        };
        m.gem_level_col = gem_varies(&UiListing::gem_level);
        m.gem_quality_col = gem_varies(&UiListing::gem_quality);
        // The trade search's estimate: there before the search, so the card
        // doesn't grow when it comes in.
        UiPriceRow trade;
        trade.label = "Trade";
        trade.answer = true;
        trade.trade = true;
        trade.rule = !m.price_rows.empty();
        if (reply->summary) {
            const TradeSummary& s = *reply->summary;
            // "≤": the low end is old listings, likely sold or not for sale.
            Rml::String amount = (s.capped ? "≤ " : "") + s.amount;
            if (icons_get(s.currency_id)) {
                trade.main = amount;
                trade.icon = s.currency_id;
            } else {
                trade.main = amount + " " + s.currency;
            }
            if (s.chaos >= 0.1 && s.currency != small_unit_name()) trade.sub = chaos_text(s.chaos);
            trade.worth = s.chaos, trade.shown = s.currency_id;
            // "15–19 Chaos Orb" -> "15–19": the icon above names the currency.
            Rml::String range = s.range;
            Rml::String suffix = " " + s.currency;
            if (range.size() > suffix.size() && range.compare(range.size() - suffix.size(), suffix.size(), suffix) == 0)
                range.resize(range.size() - suffix.size());
            trade.meta = std::to_string(count_listings(*reply)) + " of " + thousands(reply->total) + " \u00b7 " + range;
            trade.stale = m.stale;
        } else {
            trade.note = m.searching          ? "Searching…"
                       : !m.searched          ? "Search to price this item"
                       : m.listings.empty()   ? "No listings"
                                              : "No estimate";
        }
        m.price_rows.push_back(trade);
    } else if (reply->status == "ok") {
        m.state = "prices";
        // One row per price: a single price, a currency's "each" and its
        // stack's total (the answer), or an item's variants side by side.
        for (const PriceLine& p : reply->prices) m.price_rows.push_back(ninja_row(p));
        for (size_t i = 0; i < m.price_rows.size(); i++) {
            UiPriceRow& r = m.price_rows[i];
            if (!reply->prices[i].unique.empty()) r.pick = (int)i;
            r.answer = m.price_rows.size() == 1 || r.label.rfind("Stack of", 0) == 0;
            r.rule = r.answer && i > 0;
        }
        if (!m.price_rows.empty()) {
            place_weeks(m.price_rows, m.price_rows.size(), sv.compact_graph);
            range_weeks(m.price_rows, reply->prices, pc);
        }
        Rml::String listed = reply->prices.empty() ? "" : reply->prices[0].listings;
        bool named = std::any_of(m.price_rows.begin(), m.price_rows.end(),
                                 [](const UiPriceRow& r) { return r.label == "poe.ninja"; });
        m.price_foot = joined({listed.empty() ? "" : thousands(listed) + " listed", named ? "" : "poe.ninja", reply->league,
                               reply->age_minutes >= 0 ? std::to_string(reply->age_minutes) + " min ago" : ""});
    } else {
        m.state = "status";
        m.status = !reply->message.empty() ? reply->message : reply->status;
        m.status_error = reply->status == "error";
    }

    if (reply && (m.state == "prices" || m.state == "trade")) {
        for (UiPriceRow& r : m.price_rows) reprice_row(r, pc.price_unit(), reply->rates);
        double divine = 0, chaos = 0;  // in the small unit
        for (const PriceReply::Rate& r : reply->rates) {
            if (r.currency == "divine" && r.unit == small_unit_id()) divine = r.amount;
            if (r.currency == "chaos" && r.unit == small_unit_id()) chaos = r.amount;
        }
        // PoE2: a divine in chaos too, from the two rates in exalted.
        std::vector<PriceReply::Rate> rates;
        for (const PriceReply::Rate& r : reply->rates) {
            rates.push_back(r);
            if (r.currency == "divine" && divine > 0 && chaos > 0) rates.push_back({"divine", "chaos", divine / chaos});
        }
        m.rates_row = m.state == "prices" && m.rarity == "currency";
        // A mirror's says something only about a price in its range: from a
        // tenth of one.
        double top = 0;
        bool mirror = false;  // its rate shows
        for (const UiPriceRow& r : m.price_rows) top = std::max(top, r.worth);
        for (const PriceReply::Rate& r : rates) {
            if (r.amount <= 0) continue;
            if (r.currency == "mirror" && !m.rates_row && top < r.amount * divine / 10) continue;
            UiRate u;
            // "11.8": a whole number would be a few percent off.
            u.amount = r.amount < 100 ? format("%.1f", r.amount) : amount_text(r.amount);
            u.name = currency_short(r.currency);
            u.unit_name = currency_short(r.unit);
            if (icons_get(r.currency)) u.icon = r.currency;
            if (icons_get(r.unit)) u.unit_icon = r.unit;
            m.rates.push_back(u);
            if (r.currency == "mirror") mirror = true;
        }
        if (!m.rates_row) {
            for (UiPriceRow& r : m.price_rows) r.values = other_values(r.worth, r.shown, r.sub, reply->rates, mirror);
            for (UiListing& l : m.listings) l.values = other_values(l.worth, l.shown, l.sub, reply->rates, mirror);
        }
    }

    model = std::move(m);
    handle.DirtyAllVariables();
}

void OverlayUi::Impl::sync_settings(PriceCheck& pc, Model& m) {
    const SettingsPage& s = pc.settings();
    const SettingsPage::Values& v = s.values();
    using Action = SettingsPage::Action;
    m.s_tab = (int)s.tab();
    m.s_tabs = {"Hotkeys", "General", "Price check", is_poe2() ? "Waystone check" : "Map check", "About"};
    m.s_profiles = {"I", "II", "III"};
    m.s_version = POE_WAYTRADE_VERSION;

    static const char* const descs[SettingsPage::kActions] = {
        "Price of the hovered item; closes when the mouse moves away",
        "Stays open until × or a click in the game",
        "This page",
        "Prices the item displays on screen (vault reliquaries) until you leave the area",
        "The hovered item's page on the wiki, in your browser",
        "Stash searches for rolling maps: Safe (no deadly mods) and Ready (and the minimums)",
    };
    for (int i = 0; i < SettingsPage::kActions; i++) {
        if (!SettingsPage::shown((Action)i)) continue;
        UiHotkey h;
        h.index = i;
        h.label = SettingsPage::action_label((Action)i);
        h.desc = descs[i];
        h.old = v.hotkeys[i].empty() ? "it off" : combo_label(v.hotkeys[i]);
        h.key = v.hotkeys[i].empty() ? "Off" : combo_label(v.hotkeys[i]);
        h.can_clear = SettingsPage::can_be_off((Action)i) && !v.hotkeys[i].empty();
        if (v.hotkeys[i].empty()) h.state = "off";
        if (s.capturing() == (Action)i) {
            h.key = "Press keys…";
            h.state = "capturing";
            h.can_clear = false;
        }
        if (s.warning() && (int)s.warning()->action == i) {
            h.key = combo_label(s.warning()->combo);
            h.state = "warned";
            h.can_clear = false;
        }
        m.s_hotkeys.push_back(h);
    }
    if (const auto& w = s.warning()) {
        m.s_warning = (int)w->action;
        m.s_warning_key = combo_label(w->combo);
        m.s_warning_title = m.s_warning_key + " also reaches the game";
        m.s_warning_text = "The game keeps the keyboard, so every press would do both. Add Ctrl or Alt to keep it to "
                           "the overlay.";
    }

    for (const auto& c : s.league_choices()) m.s_leagues.push_back({c.value, c.label, c.now, c.value == v.league});
    m.s_league_pinned = s.league_pinned();
    m.s_status = v.status;
    m.s_min = std::to_string(100 - v.min_percent) + "%";
    m.s_scale = std::to_string((int)std::lround(v.ui_scale * 100)) + "%";
    m.s_scale_env = ui_scale_env;
    m.s_stash_scroll = v.stash_scroll;
    m.s_desktop_cursor = v.desktop_cursor;
    m.s_auto_watch = v.auto_watch;
    m.s_gpu_tracking = v.gpu_tracking;
    m.s_heist_watch = v.heist_watch;
    m.s_displays = !is_poe2();
    m.s_startup_notice = v.startup_notice;
    m.s_copy_check = v.copy_check;
    m.s_compact_graph = v.compact_graph;
    m.s_profile = s.map_profile();
    m.s_reset_armed = s.reset_armed();
    m.s_atlas = !is_poe2();
    const SettingsPage::MapEffect& effect = v.map_effects[std::clamp(s.map_profile(), 1, 3) - 1];
    m.s_threads = effect.threads;
    m.s_profile_name = m.s_profiles[std::clamp(s.map_profile(), 1, 3) - 1];
    for (int i = 0; i < SettingsPage::kEffectFields; i++) {
        bool editing = s.effect_editing() == i;
        Rml::String value = editing ? s.effect_text() : std::to_string(effect.fields[i]);
        m.s_effects.push_back({i, SettingsPage::effect_label(i), value, editing});
    }

    m.s_about.push_back({"Overlay", POE_WAYTRADE_VERSION});
    m.s_about.push_back({"Daemon", s.loaded() ? s.daemon_version() : "not answering"});
    m.s_about.push_back({"Prices for", s.league_active().empty() ? "(loading)" : s.league_active()});
    if (!s.daemon_log().empty()) m.s_about.push_back({"Daemon log", s.daemon_log()});
    const char* log = getenv("POE_WAYTRADE_LOG");
    m.s_about.push_back({"Overlay log", log && *log ? log : "off (set POE_WAYTRADE_LOG)"});
    // Only looked up on this tab: it connects to the compositor once.
    if (s.tab() == SettingsPage::Tab::About)
        m.s_about.push_back({"Typing in panels", pc.typing_supported()
                                                     ? "yes (layer-shell)"
                                                     : "no: needs KDE Plasma, Sway, Hyprland or another "
                                                       "compositor with layer-shell"});
    m.s_note = s.note();
    m.s_note_error = s.note_error();
}

void OverlayUi::Impl::sync_roller(PriceCheck& pc, Model& m) {
    const MapRoller& r = pc.roller();
    m.r_profile = r.profile();
    for (int i = 0; i < MapRoller::kWants; i++) {
        const MapRoller::Want& w = r.wants()[i];
        UiWant u{i, MapRoller::want_label(i), "", "", w.on, r.editing() == i};
        u.value = u.editing ? r.edit_text() : std::to_string(w.min);
        // The tooltip's number is what the search matches; the atlas tree
        // raises it in the map (the map check shows the same).
        if (r.effect() > 0 && w.min > 0) u.hint = "→ +" + std::to_string(w.min * (100 + r.effect()) / 100) + "%";
        m.r_wants.push_back(u);
    }
    m.r_pending = r.pending();
    m.r_last = r.last() == MapRoller::Search::Safe ? "safe" : "ready";
    // Lengths only matter near the game's limit: the longer search's, once
    // it's past 80% of it. (Ready has Safe's terms and more, but Safe is
    // checked too in case nothing is ticked.)
    MapRoller::Search longer = r.length(MapRoller::Search::Ready) >= r.length(MapRoller::Search::Safe)
                                   ? MapRoller::Search::Ready
                                   : MapRoller::Search::Safe;
    int longest = r.length(longer);
    if (longest * 5 > r.limit() * 4)
        m.r_length = std::string(longer == MapRoller::Search::Ready ? "Ready" : "Safe") + " search " +
                     std::to_string(longest) + " / " + std::to_string(r.limit()) + " characters";
    m.r_over = longest > r.limit();
    static const char* const names[] = {"I", "II", "III"};
    const char* name = names[std::clamp(r.profile(), 1, 3) - 1];
    if (!r.loaded()) m.r_deadly = "Asking the daemon…";
    else if (r.deadly() == 0) m.r_deadly = std::string("No deadly mods in ") + name + ": mark some in the map check";
    else m.r_deadly = std::to_string(r.deadly()) + " deadly mod" + (r.deadly() == 1 ? "" : "s") + " in " + name;
    if (!r.broad().empty())
        m.r_broad = "\"" + r.broad()[0] + "\"" +
                    (r.broad().size() > 1 ? " (+" + std::to_string(r.broad().size() - 1) + " more)" : "") +
                    " has no wording of its own: some maps with similar mods are greyed too";
    KeyCombo key = pc.settings().values().hotkeys[(int)SettingsPage::Action::MapRoll];
    if (r.typing()) m.r_hint = "Type a number · Tab: next · Enter: done · Esc: cancel";
    else if (!key.empty()) m.r_hint = combo_label(key) + " again repeats the lit button";
    m.r_note = r.note();
    m.r_note_error = r.note_error();
}

void OverlayUi::Impl::update_toast(PriceCheck& pc, VkExtent2D extent) {
    auto it = docs.find(kToastDoc);
    if (it == docs.end()) return;
    Rml::ElementDocument* doc = it->second;
    double now = system.GetElapsedTime();
    // Waits for the settings (or a moment without them), which can turn it off.
    if (pc.settings().loaded() && !pc.settings().values().startup_notice) toast_off = true;
    if (toast_off) {
        if (doc->IsVisible()) doc->Hide();
        return;
    }
    if (toast_started < 0 && (pc.settings().loaded() || now > kToastWait)) {
        toast_started = now;
        toast_fade_at = now + kToastShow - kToastFade;
        toast_state = pc.daemon_state();
        poe_log("ui: start-up notice");
    }
    double t = toast_started < 0 ? -1 : now - toast_started;
    if (t >= 0 && now < toast_fade_at + kToastFade) {
        const std::string& state = pc.daemon_state();
        if (state == "loading") {
            toast_fade_at = std::max(toast_fade_at, now + kToastReadyLinger);
        } else if (state != toast_state) {
            // Done loading (or failed): long enough to see how it ended.
            double linger = state == "error" ? kToastErrorLinger : kToastReadyLinger;
            toast_fade_at = std::max(toast_fade_at, now + linger);
        }
        toast_state = state;
    }
    if (t < 0 || now > toast_fade_at + kToastFade) {
        if (doc->IsVisible()) doc->Hide();
        return;
    }
    if (!doc->IsVisible()) doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    // Rises into place and fades in, then sinks and fades out.
    auto ease_out = [](double x) { return 1 - std::pow(1 - std::clamp(x, 0.0, 1.0), 3); };
    double in = ease_out(t / kToastIn), out = ease_out((now - toast_fade_at) / kToastFade);
    float dp = context->GetDensityIndependentPixelRatio();
    float alpha = (float)(in * (1 - out));
    float rise = (float)((1 - in) * 18 + out * 10) * dp;
    float scale = (float)(0.96 + 0.04 * in);
    doc->SetProperty(Rml::PropertyId::Opacity, Rml::Property(alpha, Rml::Unit::NUMBER));
    char transform[64];
    snprintf(transform, sizeof transform, "translateY(%.1fpx) scale(%.3f)", rise, scale);
    doc->SetProperty("transform", transform);
    // Centred just under PoE's login box (it ends at 87% of the height, on
    // any window size), so it's seen at the login screen without covering it.
    Rml::Vector2f size = doc->GetBox().GetSize(Rml::BoxArea::Border);
    float top = std::min(extent.height * 0.885f, extent.height - size.y - 8 * dp);
    doc->SetProperty(Rml::PropertyId::Left, Rml::Property(std::max(0.0f, (extent.width - size.x) / 2), Rml::Unit::PX));
    doc->SetProperty(Rml::PropertyId::Top, Rml::Property(top, Rml::Unit::PX));
}

namespace {
std::string escape_rml(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else out += c;
    }
    return out;
}
}  // namespace

void OverlayUi::Impl::update_scan_labels(const ScreenScan& scan, VkExtent2D extent) {
    auto it = docs.find(kScanDoc);
    if (it == docs.end()) return;
    Rml::ElementDocument* doc = it->second;
    std::vector<ScreenScan::Label> labels = scan.labels();
    if (labels.empty()) {
        if (doc->IsVisible()) doc->Hide();
        return;
    }
    if (!doc->IsVisible()) doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    // As many label elements as labels.
    while ((size_t)doc->GetNumChildren() < labels.size()) {
        Rml::ElementPtr e = doc->CreateElement("div");
        e->SetClass("scan-label", true);
        doc->AppendChild(std::move(e));
        scan_rml.emplace_back();
    }
    while ((size_t)doc->GetNumChildren() > labels.size()) {
        doc->RemoveChild(doc->GetLastChild());
        scan_rml.pop_back();
    }
    float dp = context->GetDensityIndependentPixelRatio();
    for (size_t i = 0; i < labels.size(); i++) {
        const ScreenScan::Label& l = labels[i];
        Rml::Element* e = doc->GetChild((int)i);
        // The amount with its currency's icon, once that's here; else as text.
        std::string rml = !l.icon.empty() && icons_get(l.icon)
                              ? "<div class=\"scan-price\"><img class=\"scan-icon\" src=\"icon:" + l.icon + "\"/>" +
                                    escape_rml(l.amount) + "</div>"
                              : "<div class=\"scan-price\">" + escape_rml(l.price) + "</div>";
        if (!l.title.empty()) rml += "<div class=\"scan-title\">" + escape_rml(l.title) + "</div>";
        if (!l.note.empty()) rml += "<div class=\"scan-note\">" + escape_rml(l.note) + "</div>";
        if (rml != scan_rml[i]) {
            e->SetInnerRML(rml);
            scan_rml[i] = rml;
        }
        e->SetClass("best", l.best);
        e->SetClass("pending", l.pending);
        // Centred above the plate, from last frame's size (a new label's
        // first frame may sit a little off).
        Rml::Vector2f size = e->GetBox().GetSize(Rml::BoxArea::Border);
        float left = std::clamp(l.x - size.x / 2, 0.0f, std::max(0.0f, (float)extent.width - size.x));
        float top = l.y - size.y - 4 * dp;
        if (top < 2 * dp) top = 2 * dp;  // a plate at the top: over it, rather than off screen
        e->SetProperty(Rml::PropertyId::Left, Rml::Property(left, Rml::Unit::PX));
        e->SetProperty(Rml::PropertyId::Top, Rml::Property(top, Rml::Unit::PX));
    }
}

void OverlayUi::Impl::update_rune_labels(const PriceCheck& pc, VkExtent2D extent) {
    auto it = docs.find(kRuneDoc);
    if (it == docs.end()) return;
    Rml::ElementDocument* doc = it->second;
    const std::vector<PriceCheck::RuneTag>& tags = pc.rune_tags();
    if (tags.empty()) {
        if (doc->IsVisible()) doc->Hide();
        return;
    }
    if (!doc->IsVisible()) doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    while ((size_t)doc->GetNumChildren() < tags.size()) {
        Rml::ElementPtr e = doc->CreateElement("div");
        e->SetClass("scan-label", true);
        e->SetClass("rune-label", true);
        doc->AppendChild(std::move(e));
        rune_rml.emplace_back();
    }
    while ((size_t)doc->GetNumChildren() > tags.size()) {
        doc->RemoveChild(doc->GetLastChild());
        rune_rml.pop_back();
    }
    for (size_t i = 0; i < tags.size(); i++) {
        const PriceCheck::RuneTag& t = tags[i];
        Rml::Element* e = doc->GetChild((int)i);
        // The amount with its currency's icon, once that's here; else as
        // text. "?": no price.
        std::string rml;
        if (t.chaos < 0) {
            rml = "<div class=\"scan-price\">?</div>";
        } else {
            bool divine = t.divine >= 1;
            std::string amount = amount_text(divine ? t.divine : t.chaos);
            const char* icon = divine ? "divine" : small_unit_id();
            rml = icons_get(icon) ? "<div class=\"scan-price\"><img class=\"scan-icon\" src=\"icon:" +
                                        std::string(icon) + "\"/>" + escape_rml(amount) + "</div>"
                                  : "<div class=\"scan-price\">" + escape_rml(amount) +
                                        (divine ? " div" : small_unit_suffix()) + "</div>";
        }
        if (rml != rune_rml[i]) {
            e->SetInnerRML(rml);
            rune_rml[i] = rml;
        }
        e->SetClass("best", t.best);
        e->SetClass("pending", t.chaos < 0);
        // Its left edge at the tag's place, centred on the row (from last
        // frame's size), kept on screen.
        Rml::Vector2f size = e->GetBox().GetSize(Rml::BoxArea::Border);
        float left = std::clamp(t.x, 0.0f, std::max(0.0f, (float)extent.width - size.x));
        float top = std::clamp(t.y - size.y / 2, 0.0f, std::max(0.0f, (float)extent.height - size.y));
        e->SetProperty(Rml::PropertyId::Left, Rml::Property(left, Rml::Unit::PX));
        e->SetProperty(Rml::PropertyId::Top, Rml::Property(top, Rml::Unit::PX));
    }
}

// Like Awakened PoE Trade: an item checked in the inventory (right half)
// gets the panel right against the inventory's left edge, one in the stash
// (left half) right against the stash's right edge. PoE's side panels are
// 986/1600 of the window height wide.
void OverlayUi::Impl::place(PriceCheck& pc, VkExtent2D extent) {
    const char* was_shown = shown_panel;
    shown_panel = panel_doc(pc);
    if (pc.check_id() == placed_check) {
        // Switching between price and map check: the other panel opens where
        // this one is, which is where it was dragged to.
        auto from = docs.find(was_shown), to = docs.find(shown_panel);
        if (shown_panel == was_shown || from == docs.end() || to == docs.end()) return;
        Rml::Vector2f pos = from->second->GetAbsoluteOffset(Rml::BoxArea::Border);
        to->second->SetClass("preview-right", from->second->IsClassSet("preview-right"));
        to->second->SetProperty(Rml::PropertyId::Left, Rml::Property(pos.x, Rml::Unit::PX));
        to->second->SetProperty(Rml::PropertyId::Top, Rml::Property(pos.y, Rml::Unit::PX));
        return;
    }
    placed_check = pc.check_id();
    auto it = docs.find(shown_panel);
    float ax, ay;
    if (it == docs.end() || !pc.anchor(&ax, &ay)) return;
    float panel = extent.height * 986.0f / 1600.0f;
    float width = 370 * context->GetDensityIndependentPixelRatio();
    bool by_inventory = ax > extent.width / 2.0f;
    float left = by_inventory ? extent.width - panel - width : panel;
    // Listing previews open away from the inventory/stash the panel sits on.
    it->second->SetClass("preview-right", !by_inventory);
    it->second->SetProperty(Rml::PropertyId::Left, Rml::Property(left, Rml::Unit::PX));
    it->second->SetProperty(Rml::PropertyId::Top, Rml::Property(extent.height * 0.08f, Rml::Unit::PX));
}

// Price check mods that don't fit on their line (they end in "…") get
// "cut", which lets hovering show their full text. Takes effect next frame.
void OverlayUi::Impl::mark_cut_mods() {
    auto it = docs.find(kPriceDoc);
    if (it == docs.end() || !it->second->IsVisible()) return;
    Rml::ElementList mods;
    it->second->GetElementsByClassName(mods, "mod");
    for (Rml::Element* mod : mods) {
        bool cut = mod->GetScrollWidth() > mod->GetClientWidth() + 0.5f;
        if (Rml::Element* cell = mod->GetParentNode(); cell && cell->IsClassSet("cut") != cut) cell->SetClass("cut", cut);
    }
}

bool OverlayUi::Impl::keep_on_screen(const char* path, VkExtent2D extent) {
    auto it = docs.find(path);
    if (it == docs.end() || !it->second->IsVisible()) return false;
    Rml::ElementDocument* doc = it->second;
    float margin = 16 * context->GetDensityIndependentPixelRatio();
    Rml::Vector2f pos = doc->GetAbsoluteOffset(Rml::BoxArea::Border);
    Rml::Vector2f size = doc->GetBox().GetSize(Rml::BoxArea::Border);
    float x = std::clamp(pos.x, margin, std::max(margin, extent.width - margin - size.x));
    float y = std::clamp(pos.y, margin, std::max(margin, extent.height - margin - size.y));
    if (std::abs(x - pos.x) < 0.5f && std::abs(y - pos.y) < 0.5f) return false;
    doc->SetProperty(Rml::PropertyId::Left, Rml::Property(x, Rml::Unit::PX));
    doc->SetProperty(Rml::PropertyId::Top, Rml::Property(y, Rml::Unit::PX));
    return true;
}

// Marks for the active profile, dangerous mods first, and a one-line verdict
// readable at a glance. Both stay one line/one order while the panel is open,
// so marking a mod doesn't move anything.
// Like a PoE tooltip: name and base, item level (and DPS), then the mods
// with a divider after the enchants/implicits.
void OverlayUi::Impl::fill_preview(const TradeListing& l, UiListing& u) {
    Rml::String ilvl, dps, sockets;
    Rml::Vector<UiPreviewLine> influences;
    bool before_explicits = false;
    for (const auto& [kind, text, tier] : l.preview) {
        if (kind == "rarity") u.rarity = text;
        else if (kind == "name") u.name = text;
        else if (kind == "base") u.base = text;
        else if (kind == "ilvl" && u.rarity != "gem") ilvl = "Item level " + text;
        else if (kind == "gem") ilvl = text;  // "Level 20 · 23%"
        else if (kind == "dps") dps = text;
        else if (kind == "sockets") sockets = text;
        else if (kind == "quality") {
            // Like PoE's tooltip: the properties, then a divider before the mods.
            u.lines.push_back({kind, text, ""});
            u.lines.push_back({"divider", "", ""});
        } else if (kind == "icon") {
            if (Rml::String id = item_icon_id(text); icons_get(id)) u.item_icon = id;
        } else if (kind == "cells") {
            // PoE's inventory cells, a little smaller.
            int w = 1, h = 1;
            sscanf(text.c_str(), "%d %d", &w, &h);
            u.icon_w = kPreviewCell * std::clamp(w, 1, 4);
            u.icon_h = kPreviewCell * std::clamp(h, 1, 6);
        } else if (kind == "influence") {
            Rml::String name = text;
            if (!name.empty()) name[0] = (char)toupper((unsigned char)name[0]);
            influences.push_back({"influence", name + " Item", ""});
        } else {
            bool top = kind == "enchant" || kind == "implicit";
            if (top) before_explicits = true;
            else if (before_explicits) {
                u.lines.push_back({"divider", "", ""});
                before_explicits = false;
            }
            u.lines.push_back({kind, text, tier > 0 ? "T" + std::to_string(tier) : ""});
        }
    }
    // Like PoE's item text: influences after the mods.
    if (!influences.empty()) {
        auto end = std::find_if(u.lines.begin(), u.lines.end(), [](const UiPreviewLine& p) {
            return p.kind == "mirrored" || p.kind == "corrupted" || p.kind == "unidentified";
        });
        u.lines.insert(end, influences.begin(), influences.end());
    }
    // Sockets go on the image, like in game; in words until it and the
    // socket images are here.
    // PoE2's rune sockets stay in words ("3 rune sockets"): the sprites are
    // PoE1's.
    bool drawn = !is_poe2() && !u.item_icon.empty() && u.icon_w > 0 && icons_get(kSocketSprite);
    if (drawn) place_sockets(sockets, u);
    for (const Rml::String& part : {ilvl, drawn ? "" : sockets, dps})
        if (!part.empty()) u.meta += (u.meta.empty() ? "" : " · ") + part;
    u.has_preview = !u.base.empty();
    if (l.count > 1)
        u.more = "+ " + std::to_string(l.count - 1) + " more at this price";
}

// As the trade site lays sockets out (its CSS, at 47.46px a cell): a
// one-cell-wide item stacks them; a wider one fills two columns, snaking
// (left-right, then right-left), the block centred on the item. Images from
// the socket sprite sheet (daemon/src/trade.rs SOCKET_SPRITE).
void OverlayUi::Impl::place_sockets(const Rml::String& text, UiListing& u) {
    // "R-G-B B" -> colours, and whether each links to the one before.
    Rml::Vector<std::pair<Rml::String, bool>> sockets;
    bool linked = false;
    Rml::String colour;
    for (size_t i = 0; i <= text.size(); i++) {
        char c = i < text.size() ? text[i] : ' ';
        if (c != '-' && c != ' ') {
            colour += c;
            continue;
        }
        if (!colour.empty()) sockets.push_back({colour, linked});
        colour.clear();
        linked = c == '-';
    }
    if (sockets.empty()) return;
    // Sprite sheet parts: sockets by colour (abyssal, resonator too), links.
    auto socket_rect = [](const Rml::String& c) {
        return c == "R" ? "140 35 35 35" : c == "G" ? "70 105 35 35" : c == "B" ? "105 35 35 35"
             : c == "A" ? "35 70 35 35" : c == "DV" ? "105 70 35 35" : "140 70 35 35";
    };
    const float scale = kPreviewCell / 47.4645f;
    int n = (int)sockets.size();
    int cols = u.icon_w > kPreviewCell * 1.5f ? std::min(2, n) : 1;
    int rows = (n + cols - 1) / cols;
    float ox = (u.icon_w - cols * kPreviewCell) / 2, oy = (u.icon_h - rows * kPreviewCell) / 2;
    Rml::Vector<Rml::Vector2f> centres;
    for (int i = 0; i < n; i++) {
        int row = i / cols, col = i % cols;
        if (row % 2 == 1 && cols == 2) col = 1 - col;
        Rml::Vector2f c{ox + (col + 0.5f) * kPreviewCell, oy + (row + 0.5f) * kPreviewCell};
        centres.push_back(c);
        float size = 35 * scale;
        u.sockets.push_back({c.x - size / 2, c.y - size / 2, size, size, socket_rect(sockets[i].first)});
    }
    for (int i = 1; i < n; i++) {
        if (!sockets[i].second) continue;
        Rml::Vector2f mid = (centres[i - 1] + centres[i]) * 0.5f;
        bool across = std::abs(centres[i].x - centres[i - 1].x) > 1;
        float w = (across ? 38 : 15) * scale, h = (across ? 15 : 38) * scale;
        u.sockets.push_back({mid.x - w / 2, mid.y - h / 2, w, h, across ? "175 0 38 15" : "175 15 15 38"});
    }
}

void OverlayUi::Impl::sync_map(const PriceReply& reply, uint64_t check_id, Model& m) {
    m.profile = std::clamp(reply.profile, 1, 3);
    for (const MapStat& s : reply.map_stats) {
        Rml::String label = s.label;
        if (label == "Item Quantity") label = "Quantity";
        else if (label == "Item Rarity") label = "Rarity";
        else if (label == "Monster Pack Size") label = "Pack size";
        // The profile picked on the panel, before the daemon has it.
        size_t p = (size_t)m.profile - 1;
        m.map_stats.push_back({label, p < s.by_profile.size() ? s.by_profile[p] : s.value});
    }

    int deadly = 0, warnings = 0, good = 0, unmarked = 0;
    std::vector<UiMapMod> mods;
    for (size_t i = 0; i < reply.map_mods.size(); i++) {
        const MapMod& mod = reply.map_mods[i];
        char mark = (size_t)(m.profile - 1) < mod.marks.size() ? mod.marks[m.profile - 1] : '-';
        UiMapMod u{(int)i, mod.text, "", ""};
        if (mark == 'd') u.mark = "deadly", u.tag = "Deadly", deadly++;
        else if (mark == 'w') u.mark = "warning", u.tag = "Warning", warnings++;
        else if (mark == 'g') u.mark = "good", u.tag = "Good", good++;
        else unmarked++;
        mods.push_back(u);
    }

    if (check_id != map_order_check || m.profile != map_order_profile || map_order.size() != mods.size()) {
        map_order_check = check_id;
        map_order_profile = m.profile;
        auto rank = [](const UiMapMod& u) { return u.mark == "deadly" ? 0 : u.mark == "warning" ? 1 : u.mark == "good" ? 2 : 3; };
        std::vector<UiMapMod> sorted = mods;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [&](const UiMapMod& a, const UiMapMod& b) { return rank(a) < rank(b); });
        map_order.clear();
        for (const UiMapMod& u : sorted) map_order.push_back(u.index);
    }
    for (int i : map_order) m.map_mods.push_back(mods[i]);

    auto count = [](int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
    if (deadly || warnings) {
        m.verdict_kind = deadly ? "deadly" : "warning";
        if (deadly) m.verdict = count(deadly, "deadly mod", "deadly mods");
        if (warnings) m.verdict += (deadly ? " · " : "") + count(warnings, "warning", "warnings");
    } else {
        m.verdict_kind = "clean";
        m.verdict = reply.map_mods.empty() ? "No mods" : "No dangerous mods";
    }
    if (good) m.verdict += " · " + count(good, "good mod", "good mods");
    // Mods nobody has judged yet are easy to skim past: count them too.
    if (unmarked) m.verdict += " · " + count(unmarked, "unmarked", "unmarked");
}

void OverlayUi::Impl::sync_debug(WaylandInput* input, VkExtent2D extent) {
    Rml::Vector<Rml::String> lines;
    char buf[160];
    snprintf(buf, sizeof(buf), "Swapchain %ux%u", extent.width, extent.height);
    lines.push_back(buf);
    if (input) {
        snprintf(buf, sizeof(buf), "Wayland: %s, focus %s", input->status(), input->focused() ? "yes" : "no");
        lines.push_back(buf);
        snprintf(buf, sizeof(buf), "Last key %u %s", input->last_key(), input->last_key_down() ? "down" : "up");
        lines.push_back(buf);
        snprintf(buf, sizeof(buf), "Clipboard #%llu, %zu bytes", (unsigned long long)input->clipboard_seq(),
                 input->clipboard_text().size());
        lines.push_back(buf);
        snprintf(buf, sizeof(buf), "Pointer over overlay: %s, scale %.3f", input->pointer_inside() ? "yes" : "no",
                 input->scale());
        lines.push_back(buf);
    } else {
        lines.push_back("No Wayland input (X11 isn't supported)");
    }
    if (lines != model.debug_lines) {
        model.debug_lines = std::move(lines);
        handle.DirtyVariable("debug_lines");
    }
}
