//! Map danger check (like Awakened PoE Trade's): the user marks map mods as
//! deadly, warning or good, per profile, and every checked map shows them.

use crate::item::{Item, ModKind};
use crate::trade::templatize;
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::io;
use std::path::PathBuf;

pub const PROFILES: usize = 3;

/// Marks for a fresh install, applied to every profile. Texts are GGG's stat
/// texts (they're also what map items say, apart from numbers and signs).
const DEFAULTS: &[(&str, char)] = &[
    ("Monsters reflect #% of Physical Damage", 'd'),
    ("Monsters reflect #% of Elemental Damage", 'd'),
    ("Players cannot Regenerate Life, Mana or Energy Shield", 'd'),
    ("Players have #% to all maximum Resistances", 'w'),
    ("Players have #% less Recovery Rate of Life and Energy Shield", 'w'),
    ("Cannot Leech Life from Monsters", 'w'),
    ("Monsters cannot be Leeched from", 'w'),
    ("Players are Cursed with Elemental Weakness", 'w'),
    ("Players are Cursed with Temporal Chains", 'w'),
    ("Players are Cursed with Vulnerability", 'w'),
    ("Players are Cursed with Enfeeble", 'w'),
    ("Buffs on Players expire #% faster", 'w'),
    ("Monsters are Hexproof", 'w'),
    ("Area contains two Unique Bosses", 'g'),
];

/// PoE2's waystone marks for a fresh install, from the trade site's stat
/// texts for waystone mods.
const POE2_DEFAULTS: &[(&str, char)] = &[
    ("Players and their Minions deal no damage for 3 out of every 10 seconds", 'd'),
    ("#% maximum Player Resistances", 'w'),
    ("Players have #% less Recovery Rate of Life and Energy Shield", 'w'),
    ("Players gain #% reduced Flask Charges", 'w'),
    ("Players are periodically Cursed with Elemental Weakness", 'w'),
    ("Players are periodically Cursed with Temporal Chains", 'w'),
    ("Players are periodically Cursed with Enfeeble", 'w'),
    ("Monsters fire # additional Projectiles", 'w'),
    ("Monsters have #% chance to steal Power, Frenzy and Endurance charges on Hit", 'w'),
];

fn defaults() -> &'static [(&'static str, char)] {
    match crate::game::current() {
        crate::game::Game::Poe1 => DEFAULTS,
        crate::game::Game::Poe2 => POE2_DEFAULTS,
    }
}

/// Map-like items, as PoE names their item class.
const MAP_CLASSES: &[&str] = &[
    "Maps",
    "Waystones",      // PoE2's
    "Misc Map Items", // Maven's invitations
    "Contracts",
    "Heist Contracts",
    "Blueprints",
    "Heist Blueprints",
    "Expedition Logbooks",
];

pub fn is_map_like(item: &Item) -> bool {
    // Unique maps always have the same mods. An Inscribed Ultimatum is a
    // "Misc Map Item", but its trial isn't a map's; nor are PoE2's trial keys.
    MAP_CLASSES.contains(&item.class.as_str())
        && !(item.class == "Maps" && item.rarity == "Unique")
        && item.ultimatum.is_none()
        && !crate::trade::is_trial_key(item)
}

/// The key a mod's marks are stored under: its text with numbers as `#` and
/// no sign before them, so "Players have -12% to all maximum Resistances"
/// and GGG's "Players have #% to all maximum Resistances" match.
pub fn mod_key(text: &str) -> String {
    templatize(text).0.replace("+#", "#").replace("-#", "#")
}

pub struct MapMod {
    pub key: String,
    pub text: String,
}

pub struct MapInfo {
    pub title: String,
    pub subtitle: String,
    pub props: Vec<(String, String)>,
    pub mods: Vec<MapMod>,
    /// Explicit modifiers: advanced copy's headers, else lines (a mod the
    /// game wraps onto two lines counts twice then).
    pub modifiers: usize,
}

/// The atlas tree's "increased effect of Explicit Modifiers on your Maps",
/// as the game's summary of allocated atlas stats lists it: a flat
/// percentage, one per different Thread used with the map (`threads`, 0 to
/// 3), and one per explicit modifier. Numbers rather than passives, so a
/// patch only changes values. One per profile (settings.rs), as the game
/// keeps more than one atlas tree.
#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq)]
#[serde(default)]
pub struct ModEffect {
    pub flat: u32,
    pub per_thread: u32,
    pub per_mod: u32,
    pub threads: u32,
}

impl Default for ModEffect {
    /// A tree with the notables and a couple of small nodes, three Threads.
    fn default() -> ModEffect {
        ModEffect { flat: 10, per_thread: 5, per_mod: 2, threads: 3 }
    }
}

impl ModEffect {
    pub const NONE: ModEffect = ModEffect { flat: 0, per_thread: 0, per_mod: 0, threads: 0 };
    pub const MAX: u32 = 999;

    /// "10,5,2,3": flat, per Thread, per modifier, Threads.
    pub fn parse(value: &str) -> Option<ModEffect> {
        let n: Vec<u32> = value.split(',').map(|v| v.trim().parse().ok()).collect::<Option<_>>()?;
        let [flat, per_thread, per_mod, threads] = n[..] else { return None };
        let ok = [flat, per_thread, per_mod].iter().all(|&v| v <= Self::MAX) && threads <= 3;
        ok.then_some(ModEffect { flat, per_thread, per_mod, threads })
    }

    pub fn format(&self) -> String {
        format!("{},{},{},{}", self.flat, self.per_thread, self.per_mod, self.threads)
    }

    pub fn percent(&self, modifiers: usize) -> u32 {
        self.flat + self.per_thread * self.threads + self.per_mod * modifiers as u32
    }
}

/// The drop bonuses the map's explicit mods give, which their increased
/// effect raises. (The "More Currency" kind come from implicits.)
const SCALED_PROPS: &[&str] = &["Item Quantity", "Atlas Drops", "Item Rarity", "Monster Pack Size"];

/// The map's properties as the game will count them once the atlas tree's
/// increased effect applies: "+75%" -> "+75% → +103%". The tooltip shows
/// them without it. Rounded down, like the game's own rolls; approximate,
/// since part of a total can come from elsewhere (quality, implicits).
pub fn with_effect(info: &MapInfo, effect: &ModEffect) -> Vec<(String, String)> {
    let pct = effect.percent(info.modifiers);
    info.props
        .iter()
        .map(|(label, value)| {
            let n = value.strip_prefix('+').and_then(|v| v.strip_suffix('%')).and_then(|v| v.parse::<u32>().ok());
            match n {
                Some(n) if pct > 0 && n > 0 && SCALED_PROPS.contains(&label.as_str()) => {
                    (label.clone(), format!("{value} → +{}%", n * (100 + pct) / 100))
                }
                _ => (label.clone(), value.clone()),
            }
        })
        .collect()
}

pub fn analyse(item: &Item) -> MapInfo {
    let explicit: Vec<_> = item
        .mods
        .iter()
        .filter(|m| m.kind == ModKind::Explicit)
        // Advanced copy marks real mods; otherwise drop the instructions and
        // notes that follow them (full sentences, unlike mods).
        .filter(|m| if item.advanced { m.headed } else { !is_boilerplate(&m.text) })
        .collect();
    let modifiers = if item.advanced {
        let mut groups: Vec<usize> = explicit.iter().map(|m| m.group).collect();
        groups.dedup();
        groups.len()
    } else {
        explicit.len()
    };
    let mods = explicit.iter().map(|m| MapMod { key: mod_key(&m.text), text: m.text.clone() }).collect();
    let subtitle = match item.map_tier {
        Some(tier) => format!("Tier {tier} · {}", item.class),
        None => item.class.clone(),
    };
    MapInfo {
        title: item.name.clone().unwrap_or_else(|| item.base.clone()),
        subtitle: if item.corrupted { format!("{subtitle} · Corrupted") } else { subtitle },
        props: item.map_props.clone(),
        mods,
        modifiers,
    }
}

fn is_boilerplate(line: &str) -> bool {
    line.ends_with('.')
        || line.starts_with("Monster Level:")
        || line.starts_with("Note:")
        || matches!(line, "Corrupted" | "Unidentified" | "Mirrored" | "Split")
}

// ---- stored marks -----------------------------------------------------------

#[derive(Serialize, Deserialize)]
pub struct Decisions {
    /// Active profile, 1-based like the I/II/III buttons.
    pub profile: usize,
    /// mod key -> one char per profile: 'd'eadly, 'w'arning, 'g'ood, '-'.
    pub mods: BTreeMap<String, String>,
}

impl Decisions {
    fn defaults() -> Decisions {
        let mods = defaults().iter().map(|(text, d)| (mod_key(text), d.to_string().repeat(PROFILES))).collect();
        Decisions { profile: 1, mods }
    }

    fn path() -> PathBuf {
        let base = std::env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from(std::env::var_os("HOME").unwrap_or_default()).join(".config"));
        let path = crate::game::config_dir().join("map-mods.json");
        // Marks saved before the rename (poe-overlay) move over once. They
        // were PoE1's.
        let legacy = base.join("poe-overlay").join("map-mods.json");
        if crate::game::current() == crate::game::Game::Poe1 && !path.exists() && legacy.exists() {
            if let Some(dir) = path.parent() {
                let _ = std::fs::create_dir_all(dir);
            }
            match std::fs::rename(&legacy, &path) {
                Ok(()) => {
                    eprintln!("moved {} to {}", legacy.display(), path.display());
                    let _ = std::fs::remove_dir(legacy.parent().unwrap());
                }
                Err(e) => {
                    eprintln!("can't move {} to {} ({e}); reading the old file", legacy.display(), path.display());
                    return legacy;
                }
            }
        }
        path
    }

    /// The saved marks, or the defaults on first use. A file that can't be
    /// read is left alone (and reported) rather than overwritten.
    pub fn load() -> Decisions {
        let path = Self::path();
        match std::fs::read_to_string(&path) {
            Ok(s) => match serde_json::from_str::<Decisions>(&s) {
                Ok(mut d) => {
                    d.profile = d.profile.clamp(1, PROFILES);
                    d
                }
                Err(e) => {
                    eprintln!("{}: {e}; using defaults until the next change", path.display());
                    Self::defaults()
                }
            },
            Err(_) => Self::defaults(),
        }
    }

    /// Written to a temporary file and renamed, so a crash can't leave a
    /// half-written file.
    pub fn save(&self) -> io::Result<()> {
        let path = Self::path();
        std::fs::create_dir_all(path.parent().unwrap())?;
        let tmp = path.with_extension("json.tmp");
        std::fs::write(&tmp, serde_json::to_string_pretty(self).map_err(io::Error::other)?)?;
        std::fs::rename(&tmp, &path)
    }

    /// All profiles' marks for a mod, e.g. "dw-".
    pub fn get(&self, key: &str) -> String {
        let mut s = self.mods.get(key).cloned().unwrap_or_default();
        while s.chars().count() < PROFILES {
            s.push('-');
        }
        s
    }

    /// `profile` is 1-based; `decision` one of d/w/g/-.
    pub fn set(&mut self, profile: usize, key: &str, decision: char) -> bool {
        if !(1..=PROFILES).contains(&profile) || !"dwg-".contains(decision) || key.is_empty() {
            return false;
        }
        let mut chars: Vec<char> = self.get(key).chars().collect();
        chars[profile - 1] = decision;
        if chars.iter().all(|&c| c == '-') {
            self.mods.remove(key);
        } else {
            self.mods.insert(key.to_string(), chars.into_iter().collect());
        }
        true
    }

    /// One profile's marks back to the defaults (1-based); the others stay.
    pub fn reset(&mut self, profile: usize) -> bool {
        if !(1..=PROFILES).contains(&profile) {
            return false;
        }
        let defaults = Self::defaults();
        let keys: Vec<String> = self.mods.keys().chain(defaults.mods.keys()).cloned().collect();
        for key in keys {
            let default = defaults.get(&key).chars().nth(profile - 1).unwrap_or('-');
            self.set(profile, &key, default);
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::item;

    const MAP: &str = "Item Class: Maps\nRarity: Rare\nHaunted Glade\nStrand Map\n--------\nMap Tier: 16\n\
                       Item Quantity: +85% (augmented)\nItem Rarity: +50% (augmented)\nMonster Pack Size: +30% (augmented)\n\
                       --------\nItem Level: 83\n--------\nMonster Level: 83\n--------\n\
                       Monsters reflect 18% of Physical Damage\nPlayers have -12% to all maximum Resistances\n\
                       Area contains two Unique Bosses\n--------\n\
                       Travel to this Map by using it in a personal Map Device. Maps can only be used once.\n";

    #[test]
    fn plain_map() {
        let item = item::parse(MAP).unwrap();
        assert!(is_map_like(&item));
        let info = analyse(&item);
        assert_eq!(info.title, "Haunted Glade");
        assert_eq!(info.subtitle, "Tier 16 · Maps");
        assert_eq!(info.props[0], ("Item Quantity".to_string(), "+85%".to_string()));
        let keys: Vec<_> = info.mods.iter().map(|m| m.key.as_str()).collect();
        assert_eq!(
            keys,
            vec![
                "Monsters reflect #% of Physical Damage",
                "Players have #% to all maximum Resistances",
                "Area contains two Unique Bosses",
            ]
        );
    }

    #[test]
    fn atlas_drops() {
        let text = "Item Class: Maps\nRarity: Rare\nGlyph Bearings\nMap (Tier 16)\n--------\n\
                    Atlas Drops: +75% (augmented)\nItem Rarity: +45% (augmented)\nMonster Pack Size: +29% (augmented)\n\
                    --------\nItem Level: 83\n--------\nMonster Level: 83\n--------\n\
                    Monsters steal Power, Frenzy and Endurance charges on Hit\n--------\n\
                    Travel to a Map of this tier or lower by using this in a personal Map Device. Maps can only be used once.\n";
        let info = analyse(&item::parse(text).unwrap());
        let props: Vec<(&str, &str)> = info.props.iter().map(|(l, v)| (l.as_str(), v.as_str())).collect();
        assert_eq!(props, [("Atlas Drops", "+75%"), ("Item Rarity", "+45%"), ("Monster Pack Size", "+29%")]);
    }

    /// The map from the Atlas Drops report, in full: six modifiers, one of
    /// them on two lines plus reminder text.
    const GLYPH: &str = "Item Class: Maps\nRarity: Rare\nGlyph Bearings\nMap (Tier 16)\n--------\n\
        Atlas Drops: +75% (augmented)\nItem Rarity: +45% (augmented)\nMonster Pack Size: +29% (augmented)\n\
        --------\nItem Level: 83\n--------\nMonster Level: 83\n--------\n\
        { Prefix Modifier \"Freezing\" (Tier: 1) — Damage, Physical, Elemental, Cold }\n\
        Monsters deal 99(90-110)% extra Physical Damage as Cold\n\
        { Prefix Modifier \"Antagonist's\" (Tier: 1) }\n26(20-30)% increased number of Rare Monsters\n\
        { Prefix Modifier \"Oppressive\" (Tier: 1) }\nMonsters have +60% chance to Suppress Spell Damage\n\
        (40% of Damage from Suppressed Hits and Ailments they inflict is prevented)\n\
        { Rare-only Suffix Modifier \"of Ghorr\" (Tier: 1) }\nArea contains an Evocator of Ghorr — Unscalable Value\n\
        { Suffix Modifier \"of Enervation\" (Tier: 1) }\nMonsters steal Power, Frenzy and Endurance charges on Hit\n\
        { Suffix Modifier \"of Insulation\" (Tier: 1) — Elemental, Fire, Cold, Lightning, Ailment }\n\
        Monsters have 70% chance to Avoid Elemental Ailments\n\
        (Elemental Ailments are Ignited, Scorched, Chilled, Frozen, Brittle, Shocked, and Sapped)\n--------\n\
        Travel to a Map of this tier or lower by using this in a personal Map Device. Maps can only be used once.\n";

    #[test]
    fn atlas_mod_effect() {
        let info = analyse(&item::parse(GLYPH).unwrap());
        assert_eq!(info.modifiers, 6);
        // 10 + 3 × 5 + 6 × 2 = 37%.
        let effect = ModEffect::default();
        assert_eq!(effect, ModEffect { flat: 10, per_thread: 5, per_mod: 2, threads: 3 });
        assert_eq!(effect.percent(info.modifiers), 37);
        let props = with_effect(&info, &effect);
        let props: Vec<(&str, &str)> = props.iter().map(|(l, v)| (l.as_str(), v.as_str())).collect();
        assert_eq!(
            props,
            [("Atlas Drops", "+75% → +102%"), ("Item Rarity", "+45% → +61%"), ("Monster Pack Size", "+29% → +39%")]
        );
        // None at all: as the tooltip says.
        assert_eq!(with_effect(&info, &ModEffect::NONE), info.props);
    }

    #[test]
    fn effect_text() {
        assert_eq!(
            ModEffect::parse(" 16, 0,3 ,1"),
            Some(ModEffect { flat: 16, per_thread: 0, per_mod: 3, threads: 1 })
        );
        assert_eq!(ModEffect::default().format(), "10,5,2,3");
        for bad in ["", "10,5,2", "10,5,2,3,4", "10,5,2,4", "1000,5,2,3", "-1,5,2,3", "a,5,2,3"] {
            assert_eq!(ModEffect::parse(bad), None, "{bad:?}");
        }
    }

    #[test]
    fn plain_copy_counts_lines() {
        let info = analyse(&item::parse(MAP).unwrap());
        assert_eq!(info.modifiers, 3);
        let effect = ModEffect { flat: 10, ..ModEffect::NONE };
        assert_eq!(with_effect(&info, &effect)[0].1, "+85% → +93%");
    }

    #[test]
    fn advanced_map() {
        // Every mod has a header; the instructions section has none.
        let text = MAP
            .replace(
                "Monsters reflect 18% of Physical Damage\n",
                "{ Prefix Modifier \"Punishing\" (Tier: 1) }\nMonsters reflect 18(15-18)% of Physical Damage\n",
            )
            .replace(
                "Players have -12% to all maximum Resistances\n",
                "{ Suffix Modifier \"of Exposure\" }\nPlayers have -12(-12--9)% to all maximum Resistances\n",
            )
            .replace(
                "Area contains two Unique Bosses\n",
                "{ Prefix Modifier \"Twinned\" }\nArea contains two Unique Bosses\n",
            );
        let info = analyse(&item::parse(&text).unwrap());
        let keys: Vec<_> = info.mods.iter().map(|m| m.key.as_str()).collect();
        assert_eq!(
            keys,
            vec![
                "Monsters reflect #% of Physical Damage",
                "Players have #% to all maximum Resistances",
                "Area contains two Unique Bosses",
            ]
        );
        assert_eq!(info.mods[0].text, "Monsters reflect 18% of Physical Damage");
        assert_eq!(info.mods[1].text, "Players have -12% to all maximum Resistances");
    }

    #[test]
    fn defaults_and_marks() {
        let mut d = Decisions::defaults();
        assert_eq!(d.get("Monsters reflect #% of Physical Damage"), "ddd");
        assert_eq!(d.get("Area contains two Unique Bosses"), "ggg");
        assert_eq!(d.get("Unknown mod"), "---");
        assert!(d.set(2, "Unknown mod", 'w'));
        assert_eq!(d.get("Unknown mod"), "-w-");
        assert!(d.set(2, "Unknown mod", '-'));
        assert!(!d.mods.contains_key("Unknown mod"));
        assert!(!d.set(4, "x", 'd'));
        assert!(!d.set(1, "x", 'q'));
    }

    #[test]
    fn not_maps() {
        let ring = item::parse("Item Class: Rings\nRarity: Rare\nDoom Loop\nSapphire Ring\n").unwrap();
        assert!(!is_map_like(&ring));
        let unique =
            item::parse("Item Class: Maps\nRarity: Unique\nMaelström of Chaos\nAtoll Map\n--------\nMap Tier: 5\n")
                .unwrap();
        assert!(!is_map_like(&unique));
        let ultimatum = item::parse(
            "Item Class: Misc Map Items\nRarity: Currency\nInscribed Ultimatum\n--------\nChallenge: Survive\n\
             Area Level: 69\nRequires Sacrifice: Orb of Fusing x20\nReward: Doubles sacrificed Currency\n",
        )
        .unwrap();
        assert!(!is_map_like(&ultimatum));
    }

    #[test]
    fn reset_one_profile() {
        let mut d = Decisions::defaults();
        let (key, default) = d.mods.iter().next().map(|(k, v)| (k.clone(), v.clone())).unwrap();
        d.set(1, &key, 'g');
        d.set(2, &key, 'g');
        d.set(2, "some other mod", 'd');
        assert!(d.reset(2));
        assert_eq!(d.get(&key).chars().nth(1), default.chars().nth(1));
        assert_eq!(d.get(&key).chars().next(), Some('g'));
        assert_eq!(d.get("some other mod"), "---");
        assert!(!d.reset(0) && !d.reset(4));
    }

    #[test]
    fn poe2_waystone() {
        let path = format!("{}/fixtures/poe2/items/waystone-rare.txt", env!("CARGO_MANIFEST_DIR"));
        let item = item::parse(&std::fs::read_to_string(path).unwrap()).unwrap();
        assert!(is_map_like(&item));
        let info = analyse(&item);
        assert_eq!(info.subtitle, "Tier 14 · Waystones");
        let mods: Vec<&str> = info.mods.iter().map(|m| m.text.as_str()).collect();
        assert_eq!(
            mods,
            [
                "Area has patches of Shocked Ground",
                "28% increased Monster Damage",
                "Monsters fire 2 additional Projectiles",
                "Monsters have 293% increased Critical Hit Chance",
                "+26% to Monster Critical Damage Bonus",
            ]
        );
        // PoE2's default marks are keyed like the mods they mark.
        assert!(POE2_DEFAULTS.iter().any(|(t, _)| mod_key(t) == info.mods[2].key));
        assert_eq!(mod_key("-10% maximum Player Resistances"), mod_key(POE2_DEFAULTS[1].0));
    }
}
