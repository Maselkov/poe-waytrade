//! The user's settings, from the layer's settings page.
//!
//! Saved in `$XDG_CONFIG_HOME/poe-waytrade/settings.json` (next to the map
//! marks). The layer has no JSON parser, so it reads and changes them through
//! us, as `<key>\t<value>` lines (see `lines` and `set`). Missing or unknown
//! fields fall back to the defaults, so an old file keeps working.

use serde::{Deserialize, Serialize};
use std::io;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU8, AtomicU32, Ordering};

use crate::mapcheck::{ModEffect, PROFILES};
use crate::maproll::RollSettings;
use crate::trade::{Currency, Status};

/// League settings that follow poe.ninja into each new league rather than
/// name one: the current challenge league, and its hardcore twin.
pub const AUTO_LEAGUES: &[&str] = &["auto", "auto-hardcore"];

/// The keys the layer can set, in the order they're sent.
pub const KEYS: &[&str] = &[
    "league",
    "status",
    "min_percent",
    "ui_scale",
    "hotkey.quick",
    "hotkey.locked",
    "hotkey.settings",
    "stash_scroll",
    "cursor",
    "hotkey.displays",
    "hotkey.wiki",
    "auto_watch",
    "auto_watch_areas",
    "client_log",
    "tracking",
    "heist_watch",
    "startup_notice",
    "copy_check",
    "compact_graph",
    "currency",
    "map_effect.1",
    "map_effect.2",
    "map_effect.3",
    "hotkey.map_roll",
    "map_roll.1",
    "map_roll.2",
    "map_roll.3",
];

/// Areas where the display price check starts by itself: mob-free rooms of
/// item displays (the Templar vaults), by their exact names in Client.txt.
pub const DEFAULT_WATCH_AREAS: &[&str] = &["Zealot's Vault", "Arkhon's Vault", "Scholar's Vault", "Machinist's Vault"];

#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
#[serde(default)]
pub struct Settings {
    /// "auto" (the current challenge league, from poe.ninja), "auto-hardcore"
    /// (its hardcore twin) or a name.
    pub league: String,
    /// Which listings a search starts with: instant, available or any.
    pub status: String,
    /// A ticked filter's default minimum, as a percentage of the item's roll.
    pub min_percent: u32,
    /// The panels' size, on top of the output's scale.
    pub ui_scale: f64,
    pub hotkeys: Hotkeys,
    /// Ctrl + mouse wheel switches stash tabs (the layer sends arrow keys).
    pub stash_scroll: bool,
    /// The cursor over the panels: "game" (Wine's) or "desktop" (the
    /// cursor theme's, which keeps its size with fractional scaling).
    pub cursor: String,
    /// Entering one of `auto_watch_areas` starts pricing item displays.
    pub auto_watch: bool,
    pub auto_watch_areas: Vec<String>,
    /// The game's Client.txt; "" finds it in the Steam libraries.
    pub client_log: String,
    /// How display labels follow their tooltips: "gpu" (found in each frame
    /// as it's drawn) or "cpu" (from copies a frame or two old, predicted).
    pub tracking: String,
    /// In Heist, watch for item displays (curio displays) at a slow pace,
    /// speeding up while one is in view.
    pub heist_watch: bool,
    /// The notice at start-up that the overlay is running (and loading prices).
    pub startup_notice: bool,
    /// The user's own Ctrl+C on an item opens a quick look, like Ctrl+D.
    pub copy_check: bool,
    /// The price panel draws a single price's week as a small graph in its
    /// row, as it does with several, instead of the large graph under it.
    pub compact_graph: bool,
    /// Which currencies a search's listings may be priced in: orbs (the
    /// small unit or divines) or any. Not on the settings page: the price
    /// panel's "Price" header cycles it, and the last of these is kept
    /// (Currency::is_kept).
    pub currency: String,
    /// Before `currency`: on was "orbs", off "any". Read from older files
    /// only.
    #[serde(skip_serializing)]
    pub orbs_only: Option<bool>,
    /// The atlas tree's increased effect of explicit modifiers, per map
    /// check profile: the map check scales its drop bonuses by it.
    pub map_effects: [ModEffect; PROFILES],
    /// The map roller's wanted Atlas Drops, rarity and pack size, per
    /// profile.
    pub map_rolls: [RollSettings; PROFILES],
}

/// Each a key combination as the layer matches it: modifiers and an evdev
/// key code, "ctrl+alt+32" (Ctrl+Alt+D, wherever the layout puts D).
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
#[serde(default)]
pub struct Hotkeys {
    pub quick: String,
    pub locked: String,
    pub settings: String,
    /// Prices the item displays on screen until the area changes; "" turns
    /// it off.
    pub displays: String,
    /// Opens the hovered item's page on the wiki; "" turns it off.
    pub wiki: String,
    /// Opens the map roller; "" turns it off.
    pub map_roll: String,
}

impl Default for Settings {
    fn default() -> Settings {
        Settings {
            league: "auto".to_string(),
            status: "instant".to_string(),
            min_percent: 90,
            ui_scale: 1.0,
            hotkeys: Hotkeys::default(),
            stash_scroll: true,
            cursor: "game".to_string(),
            auto_watch: true,
            auto_watch_areas: DEFAULT_WATCH_AREAS.iter().map(|a| a.to_string()).collect(),
            client_log: String::new(),
            tracking: "gpu".to_string(),
            heist_watch: true,
            startup_notice: true,
            copy_check: false,
            compact_graph: false,
            currency: "orbs".to_string(),
            orbs_only: None,
            map_effects: [ModEffect::default(); PROFILES],
            map_rolls: [RollSettings::default(); PROFILES],
        }
    }
}

impl Default for Hotkeys {
    /// The layer has the same defaults (settings_page.cpp).
    fn default() -> Hotkeys {
        // PoE2 can move with WASD, and the game sees our hotkeys too: Ctrl+D
        // would walk away from the stash. The key under Esc (41) is free
        // there. No item displays or map roller in PoE2.
        if crate::game::current() == crate::game::Game::Poe2 {
            return Hotkeys {
                quick: "ctrl+41".to_string(),
                locked: "ctrl+alt+41".to_string(),
                settings: "ctrl+alt+31".to_string(),
                displays: String::new(),
                // Ctrl+Shift+`: W walks with WASD, and Ctrl+W is a skill.
                wiki: "ctrl+shift+41".to_string(),
                // The roller's regex is PoE1's.
                map_roll: String::new(),
            };
        }
        Hotkeys {
            quick: "ctrl+32".to_string(),
            locked: "ctrl+alt+32".to_string(),
            settings: "ctrl+alt+31".to_string(),
            displays: "ctrl+alt+33".to_string(),
            wiki: "ctrl+17".to_string(),
            // Alt+D, once the old map check key (now gone: files that still
            // have "map_alias" load without it).
            map_roll: "alt+32".to_string(),
        }
    }
}

// What searches read: set from the loaded settings and on each change.
static MIN_PERCENT: AtomicU32 = AtomicU32::new(90);
static STATUS: AtomicU8 = AtomicU8::new(0);
static CURRENCY: AtomicU8 = AtomicU8::new(0);

/// The default filter minimum, as a fraction of the item's roll.
pub fn min_fraction() -> f64 {
    MIN_PERCENT.load(Ordering::Relaxed) as f64 / 100.0
}

/// The listings a search starts with.
pub fn default_status() -> Status {
    match STATUS.load(Ordering::Relaxed) {
        1 => Status::Available,
        2 => Status::Any,
        _ => Status::Instant,
    }
}

/// Which currencies a search's listings start with.
pub fn default_currency() -> Currency {
    let choices = [Currency::Orbs, Currency::Small, Currency::Divine, Currency::Chaos, Currency::Any];
    choices.get(CURRENCY.load(Ordering::Relaxed) as usize).copied().unwrap_or_default()
}

impl Settings {
    fn path() -> PathBuf {
        crate::game::config_dir().join("settings.json")
    }

    /// The saved settings, or the defaults. A file that can't be read is
    /// left alone (and reported) rather than overwritten.
    pub fn load() -> Settings {
        let path = Self::path();
        let settings = match std::fs::read_to_string(&path) {
            Ok(s) => match serde_json::from_str::<Settings>(&s) {
                Ok(loaded) => loaded.validated(),
                Err(e) => {
                    eprintln!("{}: {e}; using defaults until the next change", path.display());
                    Settings::default()
                }
            },
            Err(_) => Settings::default(),
        };
        settings.apply();
        settings
    }

    /// Written to a temporary file and renamed, like the map marks.
    pub fn save(&self) -> io::Result<()> {
        let path = Self::path();
        std::fs::create_dir_all(path.parent().unwrap())?;
        let tmp = path.with_extension("json.tmp");
        std::fs::write(&tmp, serde_json::to_string_pretty(self).map_err(io::Error::other)?)?;
        std::fs::rename(&tmp, &path)
    }

    /// Makes searches use these.
    pub fn apply(&self) {
        MIN_PERCENT.store(self.min_percent, Ordering::Relaxed);
        let status = match Status::parse(&self.status) {
            Status::Instant => 0,
            Status::Available => 1,
            Status::Any => 2,
        };
        STATUS.store(status, Ordering::Relaxed);
        let currency = match Currency::parse(&self.currency).unwrap_or_default() {
            Currency::Orbs => 0,
            Currency::Small => 1,
            Currency::Divine => 2,
            Currency::Chaos => 3,
            Currency::Any => 4,
        };
        CURRENCY.store(currency, Ordering::Relaxed);
    }

    /// A hand-edited file's bad values replaced by the defaults.
    fn validated(self) -> Settings {
        let mut out = Settings::default();
        // An older file's "orbs_only": false is any currency.
        let mut this = self;
        if this.orbs_only == Some(false) && this.currency == out.currency {
            this.currency = "any".to_string();
        }
        for key in KEYS {
            let value = this.get(key);
            if let Err(e) = out.set(key, &value) {
                eprintln!("settings.json: {key}: {e}; using the default");
            }
        }
        out
    }

    pub fn get(&self, key: &str) -> String {
        match key {
            "league" => self.league.clone(),
            "status" => self.status.clone(),
            "min_percent" => self.min_percent.to_string(),
            "ui_scale" => format_scale(self.ui_scale),
            "hotkey.quick" => self.hotkeys.quick.clone(),
            "hotkey.locked" => self.hotkeys.locked.clone(),
            "hotkey.settings" => self.hotkeys.settings.clone(),
            "stash_scroll" => if self.stash_scroll { "on" } else { "off" }.to_string(),
            "cursor" => self.cursor.clone(),
            "hotkey.displays" => self.hotkeys.displays.clone(),
            "hotkey.wiki" => self.hotkeys.wiki.clone(),
            "hotkey.map_roll" => self.hotkeys.map_roll.clone(),
            "auto_watch" => if self.auto_watch { "on" } else { "off" }.to_string(),
            "auto_watch_areas" => self.auto_watch_areas.join(";"),
            "client_log" => self.client_log.clone(),
            "tracking" => self.tracking.clone(),
            "heist_watch" => if self.heist_watch { "on" } else { "off" }.to_string(),
            "startup_notice" => if self.startup_notice { "on" } else { "off" }.to_string(),
            "copy_check" => if self.copy_check { "on" } else { "off" }.to_string(),
            "compact_graph" => if self.compact_graph { "on" } else { "off" }.to_string(),
            "currency" => self.currency.clone(),
            _ => match (effect_profile(key), roll_profile(key)) {
                (Some(p), _) => self.map_effects[p].format(),
                (_, Some(p)) => self.map_rolls[p].format(),
                _ => String::new(),
            },
        }
    }

    /// Checks and stores one value (tidied: "Ctrl+D" style combos are put in
    /// one order, scales rounded).
    pub fn set(&mut self, key: &str, value: &str) -> Result<(), String> {
        let value = value.trim();
        match key {
            "league" => {
                if value.is_empty() || value.contains(['\t', '\n']) {
                    return Err("Bad league name".to_string());
                }
                self.league = value.to_string();
            }
            "status" => {
                if !["instant", "available", "any"].contains(&value) {
                    return Err("Status is instant, available or any".to_string());
                }
                self.status = value.to_string();
            }
            "min_percent" => match value.parse::<u32>() {
                Ok(n) if (50..=100).contains(&n) => self.min_percent = n,
                _ => return Err("The default minimum is 50 to 100%".to_string()),
            },
            "ui_scale" => match value.parse::<f64>() {
                Ok(n) if (0.5..=2.0).contains(&n) => self.ui_scale = (n * 20.0).round() / 20.0,
                _ => return Err("The panel size is 50 to 200%".to_string()),
            },
            "hotkey.quick" | "hotkey.locked" | "hotkey.settings" => {
                let combo = parse_combo(value)?;
                match key {
                    "hotkey.quick" => self.hotkeys.quick = combo,
                    "hotkey.locked" => self.hotkeys.locked = combo,
                    _ => self.hotkeys.settings = combo,
                }
            }
            "hotkey.displays" => {
                self.hotkeys.displays = if value.is_empty() { String::new() } else { parse_combo(value)? };
            }
            "hotkey.wiki" => {
                self.hotkeys.wiki = if value.is_empty() { String::new() } else { parse_combo(value)? };
            }
            "hotkey.map_roll" => {
                self.hotkeys.map_roll = if value.is_empty() { String::new() } else { parse_combo(value)? };
            }
            "auto_watch" => match value {
                "on" => self.auto_watch = true,
                "off" => self.auto_watch = false,
                _ => return Err("Auto watch is on or off".to_string()),
            },
            "auto_watch_areas" => {
                self.auto_watch_areas =
                    value.split(';').map(str::trim).filter(|a| !a.is_empty()).map(str::to_string).collect();
            }
            "client_log" => {
                if !(value.is_empty() || value.starts_with('/')) {
                    return Err("Client.txt's path is absolute, or empty to find it".to_string());
                }
                self.client_log = value.to_string();
            }
            "heist_watch" => match value {
                "on" => self.heist_watch = true,
                "off" => self.heist_watch = false,
                _ => return Err("Heist watch is on or off".to_string()),
            },
            "startup_notice" => match value {
                "on" => self.startup_notice = true,
                "off" => self.startup_notice = false,
                _ => return Err("The start-up notice is on or off".to_string()),
            },
            "copy_check" => match value {
                "on" => self.copy_check = true,
                "off" => self.copy_check = false,
                _ => return Err("Ctrl+C price checks are on or off".to_string()),
            },
            "compact_graph" => match value {
                "on" => self.compact_graph = true,
                "off" => self.compact_graph = false,
                _ => return Err("The compact price graph is on or off".to_string()),
            },
            "currency" => match Currency::parse(value) {
                Some(c) if c.is_kept() => self.currency = c.as_str().to_string(),
                _ => return Err("The kept listings' currency is orbs or any".to_string()),
            },
            "tracking" => {
                if !["gpu", "cpu"].contains(&value) {
                    return Err("Tracking is gpu or cpu".to_string());
                }
                self.tracking = value.to_string();
            }
            "stash_scroll" => match value {
                "on" => self.stash_scroll = true,
                "off" => self.stash_scroll = false,
                _ => return Err("Stash scroll is on or off".to_string()),
            },
            "cursor" => {
                if !["game", "desktop"].contains(&value) {
                    return Err("The cursor is game or desktop".to_string());
                }
                self.cursor = value.to_string();
            }
            _ => match (effect_profile(key), roll_profile(key)) {
                (Some(p), _) => {
                    self.map_effects[p] = ModEffect::parse(value)
                        .ok_or("Explicit modifier effect is three numbers to 999% and 0 to 3 Threads")?;
                }
                (_, Some(p)) => {
                    self.map_rolls[p] =
                        RollSettings::parse(value).ok_or("The map roller wants Atlas Drops, rarity and pack size")?;
                }
                _ => return Err(format!("Unknown setting {key}")),
            },
        }
        Ok(())
    }

    /// `setting <key> <value>` lines for the layer.
    pub fn lines(&self) -> String {
        KEYS.iter().map(|k| format!("setting\t{k}\t{}\n", self.get(k))).collect()
    }
}

/// "map_effect.2" -> 1: the profile's index.
fn effect_profile(key: &str) -> Option<usize> {
    let p: usize = key.strip_prefix("map_effect.")?.parse().ok()?;
    (1..=PROFILES).contains(&p).then(|| p - 1)
}

/// "map_roll.2" -> 1.
pub fn roll_profile(key: &str) -> Option<usize> {
    let p: usize = key.strip_prefix("map_roll.")?.parse().ok()?;
    (1..=PROFILES).contains(&p).then(|| p - 1)
}

fn format_scale(n: f64) -> String {
    let s = format!("{n:.2}");
    s.trim_end_matches('0').trim_end_matches('.').to_string()
}

/// "alt+ctrl+32" -> "ctrl+alt+32": modifiers in a fixed order, then the key.
fn parse_combo(value: &str) -> Result<String, String> {
    const MODS: [&str; 4] = ["ctrl", "alt", "shift", "super"];
    let bad = || format!("Bad key combination {value:?}");
    let mut parts: Vec<&str> = value.split('+').map(str::trim).collect();
    let code: u32 = parts.pop().and_then(|c| c.parse().ok()).ok_or_else(bad)?;
    // evdev key codes: KEY_ESC (1) up to KEY_MAX; modifiers can't be the key.
    const MODIFIER_CODES: [u32; 8] = [29, 97, 56, 100, 42, 54, 125, 126];
    if !(1..0x300).contains(&code) || MODIFIER_CODES.contains(&code) {
        return Err(bad());
    }
    let mut held = [false; 4];
    for p in parts {
        let i = MODS.iter().position(|m| m.eq_ignore_ascii_case(p)).ok_or_else(bad)?;
        if held[i] {
            return Err(bad());
        }
        held[i] = true;
    }
    let mut out: Vec<String> = MODS.iter().zip(held).filter(|(_, h)| *h).map(|(m, _)| m.to_string()).collect();
    out.push(code.to_string());
    Ok(out.join("+"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn combos_are_tidied_and_checked() {
        assert_eq!(parse_combo("alt+ctrl+32").unwrap(), "ctrl+alt+32");
        assert_eq!(parse_combo("Shift+59").unwrap(), "shift+59");
        assert_eq!(parse_combo("33").unwrap(), "33");
        for bad in ["", "ctrl", "ctrl+ctrl+32", "hyper+32", "ctrl+29", "ctrl+0", "ctrl+99999", "ctrl+d"] {
            assert!(parse_combo(bad).is_err(), "{bad:?} was accepted");
        }
    }

    #[test]
    fn set_checks_values() {
        let mut s = Settings::default();
        s.set("min_percent", "80").unwrap();
        s.set("ui_scale", "1.234").unwrap();
        s.set("status", "available").unwrap();
        s.set("hotkey.quick", "alt+shift+33").unwrap();
        s.set("hotkey.map_roll", "ctrl+alt+19").unwrap();
        s.set("league", "auto-hardcore").unwrap();
        assert_eq!(s.get("league"), "auto-hardcore");
        s.set("league", "Standard").unwrap();
        s.set("stash_scroll", "off").unwrap();
        s.set("cursor", "desktop").unwrap();
        s.set("hotkey.displays", "").unwrap();
        s.set("auto_watch", "off").unwrap();
        s.set("auto_watch_areas", " Zealot's Vault ;; Arkhon's Vault").unwrap();
        s.set("client_log", "/games/poe/logs/Client.txt").unwrap();
        s.set("tracking", "cpu").unwrap();
        s.set("heist_watch", "off").unwrap();
        assert!(!s.heist_watch);
        s.set("startup_notice", "off").unwrap();
        assert!(!s.startup_notice);
        assert_eq!(s.get("startup_notice"), "off");
        assert_eq!(s.get("copy_check"), "off");
        s.set("copy_check", "on").unwrap();
        assert!(s.copy_check);
        assert_eq!(s.get("compact_graph"), "off");
        s.set("compact_graph", "on").unwrap();
        assert!(s.compact_graph);
        assert_eq!(s.get("compact_graph"), "on");
        s.set("currency", "any").unwrap();
        assert_eq!(s.get("currency"), "any");
        assert_eq!(s.get("tracking"), "cpu");
        assert_eq!(s.auto_watch_areas, ["Zealot's Vault", "Arkhon's Vault"]);
        assert_eq!(s.get("auto_watch_areas"), "Zealot's Vault;Arkhon's Vault");
        assert!(!s.auto_watch);
        assert_eq!(s.hotkeys.displays, "");
        s.set("hotkey.wiki", "").unwrap();
        assert_eq!(s.get("hotkey.wiki"), "", "the wiki key can be off");
        assert_eq!(s.min_percent, 80);
        assert_eq!(s.get("cursor"), "desktop");
        assert!(!s.stash_scroll);
        assert_eq!(s.get("stash_scroll"), "off");
        assert_eq!(s.get("ui_scale"), "1.25");
        assert_eq!(s.hotkeys.quick, "alt+shift+33");
        assert_eq!(s.hotkeys.map_roll, "ctrl+alt+19");
        assert_eq!(s.get("map_effect.2"), "10,5,2,3");
        s.set("map_effect.2", "16,0,3,1").unwrap();
        assert_eq!(s.map_effects[1], ModEffect { flat: 16, per_thread: 0, per_mod: 3, threads: 1 });
        assert_eq!(s.map_effects[0], ModEffect::default(), "other profiles keep theirs");
        assert_eq!(s.get("map_effect.2"), "16,0,3,1");
        assert_eq!(s.get("map_roll.3"), "a1:70,r0:50,p0:20");
        s.set("map_roll.3", "a0:80,r1:40,p1:25").unwrap();
        assert_eq!(s.get("map_roll.3"), "a0:80,r1:40,p1:25");
        assert_eq!(s.map_rolls[0], RollSettings::default(), "other profiles keep theirs");
        s.set("hotkey.map_roll", "").unwrap();
        assert_eq!(s.get("hotkey.map_roll"), "");
        for (key, value) in [
            ("min_percent", "20"),
            ("min_percent", "x"),
            ("ui_scale", "3"),
            ("status", "online"),
            ("hotkey.quick", ""),
            ("league", ""),
            ("stash_scroll", "yes"),
            ("cursor", "theme"),
            ("auto_watch", "yes"),
            ("client_log", "logs/Client.txt"),
            ("tracking", "fast"),
            ("heist_watch", "maybe"),
            ("startup_notice", "maybe"),
            ("copy_check", "maybe"),
            ("compact_graph", "maybe"),
            ("currency", "exalted"),
            ("currency", "divine"),
            ("currency", "small"),
            ("currency", "chaos"),
            ("map_effect.1", "10,5,2"),
            ("map_effect.1", "10,5,2,4"),
            ("map_effect.0", "10,5,2,3"),
            ("map_effect.4", "10,5,2,3"),
            ("map_effect", "10,5,2,3"),
            ("map_roll.1", "a1:70"),
            ("map_roll.4", "a1:70,r0:50,p0:20"),
            ("nonsense", "1"),
        ] {
            let before = s.clone();
            assert!(s.set(key, value).is_err(), "{key}={value} was accepted");
            assert_eq!(s, before);
        }
    }

    #[test]
    fn partial_and_bad_files_fall_back_to_defaults() {
        let s: Settings = serde_json::from_str(r#"{"min_percent": 85, "hotkeys": {"quick": "alt+33"}}"#).unwrap();
        let s = s.validated();
        assert_eq!(s.min_percent, 85);
        assert_eq!(s.hotkeys.quick, "alt+33");
        assert_eq!(s.hotkeys.locked, Hotkeys::default().locked);
        assert_eq!(s.hotkeys.wiki, "ctrl+17", "missing from older files: Ctrl+W");
        assert_eq!(s.league, "auto");
        assert!(s.stash_scroll, "missing from older files: on");
        assert_eq!(s.cursor, "game", "missing from older files: the game's");
        assert!(s.auto_watch, "missing from older files: on");
        assert!(!s.copy_check, "missing from older files: off");
        assert!(!s.compact_graph, "missing from older files: off");
        assert_eq!(s.auto_watch_areas.len(), DEFAULT_WATCH_AREAS.len());
        assert_eq!(s.hotkeys.displays, "ctrl+alt+33");
        assert_eq!(s.hotkeys.map_roll, "alt+32", "missing from older files: Alt+D");
        let old: Settings = serde_json::from_str(r#"{"hotkeys": {"map_alias": "alt+32"}}"#).unwrap();
        assert_eq!(old.validated().hotkeys.map_roll, "alt+32", "the old map check key's file still loads");
        assert_eq!(s.map_rolls, [RollSettings::default(); PROFILES]);

        assert_eq!(s.currency, "orbs", "missing from older files: orbs");
        let old: Settings = serde_json::from_str(r#"{"orbs_only": false}"#).unwrap();
        assert_eq!(old.validated().currency, "any", "an older file's orbs_only off is any currency");
        let one: Settings = serde_json::from_str(r#"{"currency": "divine"}"#).unwrap();
        assert_eq!(one.validated().currency, "orbs", "divines alone aren't kept");
        let old: Settings = serde_json::from_str(r#"{"orbs_only": true}"#).unwrap();
        let old = old.validated();
        assert_eq!(old.currency, "orbs");
        assert!(!serde_json::to_string(&old).unwrap().contains("orbs_only"), "not written back");

        let s: Settings = serde_json::from_str(r#"{"stash_scroll": false}"#).unwrap();
        assert!(!s.validated().stash_scroll);

        let s: Settings = serde_json::from_str(r#"{"min_percent": 5, "ui_scale": 9, "status": "x"}"#).unwrap();
        assert_eq!(s.validated(), Settings::default());
    }

    #[test]
    fn lines_round_trip() {
        let mut s = Settings::default();
        s.set("ui_scale", "1.5").unwrap();
        let lines = s.lines();
        assert!(lines.contains("setting\tui_scale\t1.5\n"), "{lines}");
        assert!(lines.contains("setting\thotkey.locked\tctrl+alt+32\n"), "{lines}");
        let mut back = Settings::default();
        for line in lines.lines() {
            let mut f = line.split('\t').skip(1);
            back.set(f.next().unwrap(), f.next().unwrap()).unwrap();
        }
        assert_eq!(back, s);
    }
}
