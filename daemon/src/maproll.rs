//! Map roller: a stash search regex that hides maps with the profile's deadly
//! mods and keeps those with at least the wanted Atlas Drops, rarity and
//! pack size (idea from poe.re).
//!
//! The game's search is a list of terms separated by spaces, quoted when
//! they have spaces, which all must match the item's text; `!` before a
//! term means it must not. Each term is a case-insensitive regex. The whole
//! search can be at most `LIMIT` characters.
//!
//! A deadly mod is excluded by a short piece of its text that no other line
//! a map can show contains: those lines are `data/poe1-map-mods.txt`
//! (generated, see `data/refresh_map_mods.py`) plus every mod the user has
//! marked. A piece that several deadly mods share, and nothing else, stands
//! for all of them.

use serde::{Deserialize, Serialize};
use std::collections::BTreeSet;

/// The game's limit on a stash search.
pub const LIMIT: usize = 250;

/// Every line a PoE1 map shows, in `mapcheck::mod_key` form.
const MAP_LINES: &str = include_str!("../data/poe1-map-mods.txt");

/// Stash search also matches a rare map's random name ("Grave Lament"),
/// which isn't in the map lines: shorter pieces like "e l" are more likely
/// to be in one.
const MIN_TOKEN: usize = 4;

/// One wanted property: ticked, and its minimum as the tooltip shows it.
#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq)]
pub struct Want {
    pub on: bool,
    pub min: u32,
}

/// What a profile's roller asks for. Ticked properties must all match.
#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq)]
#[serde(default)]
pub struct RollSettings {
    pub atlas: Want,
    pub rarity: Want,
    pub pack: Want,
}

impl Default for RollSettings {
    fn default() -> RollSettings {
        RollSettings {
            atlas: Want { on: true, min: 70 },
            rarity: Want { on: false, min: 50 },
            pack: Want { on: false, min: 20 },
        }
    }
}

/// The properties, as `RollSettings` lists them: setting letter, label and
/// the regex for a piece of the label that no other line has. The colon
/// matters: mods say "increased Atlas Drops" and "Item Rarity" too, and the
/// search's `[^%]*` could run on from them to another line's number.
const PROPS: [(char, &str, &str); 3] =
    [('a', "Atlas Drops", "ops:"), ('r', "Item Rarity", r"rity: \+"), ('p', "Monster Pack Size", "ze:")];

impl RollSettings {
    pub const MAX: u32 = 999;

    /// Nothing ticked: the search only hides deadly mods (the roller's
    /// Safe search, for before exalting).
    pub fn none() -> RollSettings {
        let off = |want: Want| Want { on: false, ..want };
        let d = RollSettings::default();
        RollSettings { atlas: off(d.atlas), rarity: off(d.rarity), pack: off(d.pack) }
    }

    fn wants(&self) -> [Want; 3] {
        [self.atlas, self.rarity, self.pack]
    }

    /// "a1:70,r0:50,p0:20": letter, ticked (1/0) and minimum, per property.
    pub fn parse(value: &str) -> Option<RollSettings> {
        let mut wants = [Want { on: false, min: 0 }; 3];
        let parts: Vec<&str> = value.split(',').map(str::trim).collect();
        if parts.len() != PROPS.len() {
            return None;
        }
        for ((part, (letter, ..)), want) in parts.iter().zip(PROPS).zip(&mut wants) {
            let rest = part.strip_prefix(letter)?;
            let (on, min) = rest.split_once(':')?;
            want.on = match on {
                "1" => true,
                "0" => false,
                _ => return None,
            };
            want.min = min.parse().ok().filter(|&n| n <= Self::MAX)?;
        }
        let [atlas, rarity, pack] = wants;
        Some(RollSettings { atlas, rarity, pack })
    }

    pub fn format(&self) -> String {
        PROPS
            .iter()
            .zip(self.wants())
            .map(|((letter, ..), w)| format!("{letter}{}:{}", u8::from(w.on), w.min))
            .collect::<Vec<_>>()
            .join(",")
    }
}

/// The lines a token must not be in, lowercase: the map lines and `marked`
/// (mod keys the user has marked, which may be missing from the file).
pub fn universe<'a>(marked: impl IntoIterator<Item = &'a str>) -> Vec<String> {
    let lines: BTreeSet<String> =
        MAP_LINES.lines().chain(marked).map(str::trim).filter(|l| !l.is_empty()).map(str::to_lowercase).collect();
    lines.into_iter().collect()
}

pub struct Roll {
    pub regex: String,
    /// Deadly mods excluded.
    pub deadly: usize,
    /// Deadly mods whose every piece is also in another line: excluded by
    /// their whole text, which also hides maps with the other line.
    pub broad: Vec<String>,
}

impl Roll {
    pub fn length(&self) -> usize {
        self.regex.chars().count()
    }
}

/// The search for a profile: `deadly` are its deadly mods' keys.
pub fn build(deadly: &[&str], universe: &[String], settings: &RollSettings) -> Roll {
    let deadly: Vec<String> =
        deadly.iter().map(|d| d.trim().to_lowercase()).collect::<BTreeSet<_>>().into_iter().collect();
    let (tokens, broad) = exclusion_tokens(&deadly, universe);
    let mut terms = Vec::new();
    if !tokens.is_empty() {
        terms.push(format!("\"!{}\"", tokens.join("|")));
    }
    for ((_, _, label), want) in PROPS.iter().zip(settings.wants()) {
        if want.on {
            terms.push(quote(&format!("{label}[^%]*{}%", at_least(want.min))));
        }
    }
    Roll { regex: terms.join(" "), deadly: deadly.len(), broad }
}

fn quote(term: &str) -> String {
    if term.contains(' ') { format!("\"{term}\"") } else { term.to_string() }
}

/// Characters a token may have: none that mean something in a regex or
/// the search's syntax.
fn plain(c: char) -> bool {
    c.is_alphanumeric() || matches!(c, ' ' | '\'' | ',' | '-')
}

/// The fewest characters of tokens that between them are in every deadly
/// line and in no other line (greedy: the token with the most deadly lines
/// per character first). Also the deadly lines that needed their whole text.
fn exclusion_tokens(deadly: &[String], universe: &[String]) -> (Vec<String>, Vec<String>) {
    let others: Vec<&str> =
        universe.iter().map(String::as_str).filter(|l| deadly.binary_search(&l.to_string()).is_err()).collect();
    // For each start in each deadly line, the shortest piece from there
    // that no other line has: a longer one is in no more deadly lines.
    let mut candidates = BTreeSet::new();
    let mut broad = Vec::new();
    for line in deadly {
        let mut found = false;
        for segment in line.split('#') {
            let chars: Vec<char> = segment.chars().collect();
            for start in 0..chars.len() {
                if chars[start] == ' ' {
                    continue;
                }
                let mut rest: Vec<&str> = others.clone();
                for end in start + 1..=chars.len() {
                    if !plain(chars[end - 1]) {
                        break;
                    }
                    let piece: String = chars[start..end].iter().collect();
                    rest.retain(|o| o.contains(&piece));
                    if end - start >= MIN_TOKEN && rest.is_empty() && chars[end - 1] != ' ' {
                        candidates.insert(piece);
                        found = true;
                        break;
                    }
                }
            }
        }
        if !found {
            broad.push(line.clone());
        }
    }
    let mut uncovered: BTreeSet<usize> =
        deadly.iter().enumerate().filter(|(_, l)| !broad.contains(l)).map(|(i, _)| i).collect();
    let covers: Vec<(String, Vec<usize>)> = candidates
        .into_iter()
        .map(|c| {
            let lines = deadly.iter().enumerate().filter(|(_, l)| l.contains(&c)).map(|(i, _)| i).collect();
            (c, lines)
        })
        .collect();
    let mut tokens = Vec::new();
    while !uncovered.is_empty() {
        // Most new lines per character ('|' included); ties to the shorter.
        let best = covers
            .iter()
            .map(|(c, lines)| (c, lines.iter().filter(|i| uncovered.contains(i)).count()))
            .filter(|(_, n)| *n > 0)
            .max_by(|(a, na), (b, nb)| {
                let (ca, cb) = (a.chars().count() + 1, b.chars().count() + 1);
                (na * cb).cmp(&(nb * ca)).then(cb.cmp(&ca)).then(b.cmp(a))
            });
        let Some((token, _)) = best else { break };
        for (c, lines) in &covers {
            if c == token {
                for i in lines {
                    uncovered.remove(i);
                }
            }
        }
        tokens.push(token.clone());
    }
    // Lines with no piece of their own: the run of their text (between
    // numbers and characters a token can't have) in the fewest other lines,
    // so as few other maps as can be are hidden with them.
    for line in &broad {
        let best = line
            .split(|c: char| c == '#' || !plain(c))
            .map(str::trim)
            .filter(|run| run.chars().count() >= MIN_TOKEN)
            .min_by_key(|run| (others.iter().filter(|o| o.contains(run)).count(), run.len()));
        if let Some(run) = best {
            tokens.push(run.to_string());
        }
    }
    tokens.sort();
    tokens.dedup();
    (tokens, broad)
}

/// A regex for a number of up to three digits that is at least `n`, where
/// the number may also match from one of its later digits (the search has
/// `[^%]*` before it, which can take leading digits): a later part of a
/// number is never more than the number, so that only finds numbers ≥ `n`.
pub fn at_least(n: u32) -> String {
    let n = n.min(RollSettings::MAX);
    if n == 0 {
        return r"\d".to_string();
    }
    let digits: Vec<u32> = n.to_string().chars().map(|c| c.to_digit(10).unwrap()).collect();
    let len = digits.len();
    let last = digits.iter().rposition(|&d| d != 0).unwrap();
    let mut alts = Vec::new();
    let prefix = |i: usize| digits[..i].iter().map(|d| d.to_string()).collect::<String>();
    for (i, &d) in digits.iter().enumerate().take(last) {
        if d < 9 {
            alts.push(format!("{}{}{}", prefix(i), range(d + 1), r"\d".repeat(len - 1 - i)));
        }
    }
    alts.push(format!("{}{}{}", prefix(last), range(digits[last]), r"\d".repeat(len - 1 - last)));
    if len < 3 {
        alts.push(r"\d".repeat(len + 1));
    }
    if alts.len() == 1 { alts.remove(0) } else { format!("({})", alts.join("|")) }
}

/// "[7-9]", "[89]" or "9".
fn range(from: u32) -> String {
    match from {
        9 => "9".to_string(),
        8 => "[89]".to_string(),
        _ => format!("[{from}-9]"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::mapcheck::mod_key;
    use regex::RegexBuilder;

    /// A search as the game reads it: terms that all must match (or, with
    /// `!`, must not).
    struct Search(Vec<(bool, regex::Regex)>);

    impl Search {
        fn new(search: &str) -> Search {
            let mut terms = Vec::new();
            let mut term = String::new();
            let mut quoted = false;
            for c in search.chars() {
                match c {
                    '"' => quoted = !quoted,
                    ' ' if !quoted => terms.push(std::mem::take(&mut term)),
                    _ => term.push(c),
                }
            }
            terms.push(term);
            let terms = terms
                .iter()
                .filter(|t| !t.is_empty())
                .map(|t| {
                    let (negated, re) = match t.strip_prefix('!') {
                        Some(re) => (true, re),
                        None => (false, t.as_str()),
                    };
                    (negated, RegexBuilder::new(re).case_insensitive(true).build().unwrap())
                })
                .collect();
            Search(terms)
        }

        fn is_match(&self, item: &str) -> bool {
            self.0.iter().all(|(negated, re)| re.is_match(item) != *negated)
        }
    }

    fn matches(search: &str, item: &str) -> bool {
        Search::new(search).is_match(item)
    }

    #[test]
    fn numbers_at_least() {
        for n in 0..=999 {
            let re = at_least(n);
            // As the map shows it, after the label the search starts at.
            let search = Search::new(&format!("ops:[^%]*{re}%"));
            for v in 0..=999 {
                let line = format!("Atlas Drops: +{v}% (augmented)");
                assert_eq!(search.is_match(&line), v >= n, "{n} ({re}) on {v}");
            }
        }
        assert_eq!(at_least(75), r"([89]\d|7[5-9]|\d\d\d)");
        assert_eq!(at_least(80), r"([89]\d|\d\d\d)");
        assert_eq!(at_least(100), r"[1-9]\d\d");
        assert_eq!(at_least(5), r"([5-9]|\d\d)");
    }

    #[test]
    fn settings_round_trip() {
        let s = RollSettings::default();
        assert_eq!(s.format(), "a1:70,r0:50,p0:20");
        assert_eq!(RollSettings::parse(&s.format()), Some(s));
        let t = RollSettings::parse("a0:120, r1:45,p1:0").unwrap();
        assert_eq!(t.atlas, Want { on: false, min: 120 });
        assert_eq!(t.rarity, Want { on: true, min: 45 });
        assert_eq!(t.pack, Want { on: true, min: 0 });
        for bad in
            ["", "a1:70,r0:50", "r1:70,a0:50,p0:20", "a2:70,r0:50,p0:20", "a1:1000,r0:50,p0:20", "a1:x,r0:1,p0:1"]
        {
            assert_eq!(RollSettings::parse(bad), None, "{bad:?}");
        }
    }

    /// Each property's label piece is in its own line and no other one, with
    /// numbers shown the way maps show them ("+50%").
    #[test]
    fn labels_are_unique() {
        let u = universe([]);
        for (_, label, piece) in PROPS {
            let re = RegexBuilder::new(piece).case_insensitive(true).build().unwrap();
            let hits: Vec<&String> = u.iter().filter(|l| re.is_match(&l.replace('#', "+50"))).collect();
            assert_eq!(hits.len(), 1, "{piece}: {hits:?}");
            assert!(hits[0].starts_with(&label.to_lowercase()), "{piece}: {hits:?}");
        }
        // A mod naming the property, then another line's number.
        let item = "Atlas Drops: +20% (augmented)\nItem Rarity: +10% (augmented)\n\
                    This Area's Modifiers to Atlas Drops also apply to Item Rarity\nMonsters have 70% increased Area of Effect";
        let s = RollSettings { atlas: Want { on: true, min: 60 }, ..RollSettings::default() };
        assert!(!matches(&build(&[], &u, &s).regex, item));
        let s = RollSettings { rarity: Want { on: true, min: 60 }, ..RollSettings::parse("a0:0,r0:0,p0:0").unwrap() };
        assert!(!matches(&build(&[], &u, &s).regex, item));
    }

    /// Every map mod, deadly alone, gets a token that is in its line and in
    /// no other one.
    #[test]
    fn every_mod_alone() {
        let u = universe([]);
        for line in MAP_LINES.lines().filter(|l| l.contains(' ') && !l.contains(':')) {
            let (tokens, broad) = exclusion_tokens(&[line.to_lowercase()], &u);
            if !broad.is_empty() {
                // Every piece is in another line too ("Monsters have #%
                // increased Area of Effect"): still excluded, by one of its
                // runs, which also hides some other lines.
                assert_eq!(tokens.len(), 1, "{line}: {tokens:?}");
                assert!(line.to_lowercase().contains(&tokens[0]), "{line}: {}", tokens[0]);
                continue;
            }
            assert_eq!(tokens.len(), 1, "{line}: {tokens:?}");
            let others = u.iter().filter(|l| **l != line.to_lowercase() && l.contains(&tokens[0])).count();
            assert_eq!(others, 0, "{line}: {}", tokens[0]);
            assert!(line.to_lowercase().contains(&tokens[0]));
        }
    }

    const STRAND: &str = "Item Class: Maps\nRarity: Rare\nHaunted Glade\nStrand Map\n--------\nMap Tier: 16\n\
                          Atlas Drops: +85% (augmented)\nItem Rarity: +50% (augmented)\nMonster Pack Size: +30% (augmented)\n\
                          --------\nItem Level: 83\n--------\nMonster Level: 83\n--------\n\
                          Players cannot Regenerate Life, Mana or Energy Shield\nPlayers have -12% to all maximum Resistances\n\
                          Area contains two Unique Bosses\n--------\n\
                          Travel to this Map by using it in a personal Map Device. Maps can only be used once.\n";

    const GLYPH: &str = "Item Class: Maps\nRarity: Rare\nGlyph Bearings\nMap (Tier 16)\n--------\n\
                         Atlas Drops: +75% (augmented)\nItem Rarity: +45% (augmented)\nMonster Pack Size: +29% (augmented)\n\
                         --------\nItem Level: 83\n--------\nMonster Level: 83\n--------\n\
                         Monsters deal 99% extra Physical Damage as Cold\n26% increased number of Rare Monsters\n\
                         Monsters have +60% chance to Suppress Spell Damage\n\
                         Area contains an Evocator of Ghorr\nMonsters steal Power, Frenzy and Endurance charges on Hit\n\
                         Monsters have 70% chance to Avoid Elemental Ailments\n--------\n\
                         Travel to a Map of this tier or lower by using this in a personal Map Device. Maps can only be used once.\n";

    #[test]
    fn maps_are_kept_and_hidden() {
        let deadly = [
            mod_key("Players cannot Regenerate Life, Mana or Energy Shield"),
            mod_key("Monsters reflect 18% of Physical Damage"),
            mod_key("Monsters reflect 18% of Elemental Damage"),
        ];
        let deadly: Vec<&str> = deadly.iter().map(String::as_str).collect();
        let u = universe(deadly.iter().copied());
        let mut s = RollSettings::default();
        s.atlas.min = 70;
        let roll = build(&deadly, &u, &s);
        assert_eq!(roll.deadly, 3);
        assert!(roll.broad.is_empty());
        assert!(roll.length() <= LIMIT);
        assert!(!matches(&roll.regex, STRAND), "no regen: {}", roll.regex);
        assert!(matches(&roll.regex, GLYPH), "{}", roll.regex);

        s.atlas.min = 80;
        assert!(!matches(&build(&deadly, &u, &s).regex, GLYPH), "75% < 80%");
        s.atlas.min = 70;
        s.pack = Want { on: true, min: 30 };
        assert!(!matches(&build(&deadly, &u, &s).regex, GLYPH), "pack 29% < 30%");
        s.pack.min = 25;
        s.rarity = Want { on: true, min: 45 };
        assert!(matches(&build(&deadly, &u, &s).regex, GLYPH), "all of them met");

        let none = build(&[], &u, &RollSettings { atlas: Want { on: false, min: 0 }, ..s });
        assert!(!none.regex.contains('!'));
        let empty = build(&[], &u, &RollSettings::parse("a0:1,r0:1,p0:1").unwrap());
        assert_eq!(empty.regex, "");

        // Safe: only the deadly mods, so a map below the minimums is lit
        // (it gets exalted), one with a deadly mod isn't.
        let safe = build(&deadly, &u, &RollSettings::none());
        assert!(!safe.regex.contains("ops:"), "{}", safe.regex);
        assert!(!matches(&safe.regex, STRAND));
        assert!(matches(&safe.regex, &GLYPH.replace("+75%", "+5%")));
    }

    /// The two reflect mods share a token, and it's in neither good line.
    #[test]
    fn shared_token() {
        let deadly =
            [mod_key("Monsters reflect 18% of Physical Damage"), mod_key("Monsters reflect 18% of Elemental Damage")];
        let deadly: Vec<&str> = deadly.iter().map(String::as_str).collect();
        let u = universe(deadly.iter().copied());
        let roll = build(&deadly, &u, &RollSettings::parse("a0:1,r0:1,p0:1").unwrap());
        assert!(!roll.regex.contains('|'), "one token: {}", roll.regex);
        assert!(!matches(&roll.regex, "Monsters reflect 18% of Elemental Damage"));
        assert!(
            matches(&roll.regex, "Rare Monsters have Physical Thorns reflecting 400 Physical Damage"),
            "{}",
            roll.regex
        );
    }

    /// The default deadly and warning marks all fit in one search.
    #[test]
    fn many_mods_fit() {
        let keys: Vec<String> = [
            "Monsters reflect #% of Physical Damage",
            "Monsters reflect #% of Elemental Damage",
            "Players cannot Regenerate Life, Mana or Energy Shield",
            "Players have #% to all maximum Resistances",
            "Players have #% less Recovery Rate of Life and Energy Shield",
            "Cannot Leech Life from Monsters",
            "Monsters cannot be Leeched from",
            "Players are Cursed with Elemental Weakness",
            "Players are Cursed with Temporal Chains",
            "Players are Cursed with Vulnerability",
            "Players are Cursed with Enfeeble",
            "Buffs on Players expire #% faster",
            "Monsters are Hexproof",
        ]
        .iter()
        .map(|k| mod_key(k))
        .collect();
        let deadly: Vec<&str> = keys.iter().map(String::as_str).collect();
        let u = universe(deadly.iter().copied());
        let roll = build(&deadly, &u, &RollSettings::default());
        assert!(roll.length() <= LIMIT, "{} chars: {}", roll.length(), roll.regex);
        for line in &u {
            let item = format!("Atlas Drops: +90% (augmented)\n{line}");
            let hidden = !matches(&roll.regex, &item);
            let is_deadly = keys.iter().any(|k| k.to_lowercase() == *line);
            // A broad one also hides lines its whole text is in.
            let broad = roll.broad.iter().any(|b| line.contains(b.as_str()));
            assert!(hidden == is_deadly || broad, "{line}: hidden {hidden} ({})", roll.regex);
        }
    }
}
