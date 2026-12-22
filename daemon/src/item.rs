//! Parser for the text PoE puts on the clipboard when an item is copied:
//! plain, or the "advanced" copy with mod headers and roll ranges (what
//! PoE1's Ctrl+C gives now, like Ctrl+Alt+C; PoE2's Ctrl+Alt+C).
//!
//! PoE2's text has the same shape, with its own lines: one "Requires: Level
//! 65, 121 Str" line, rune sockets ("Sockets: S S"), mods from runes marked
//! "(rune)", desecrated mods, "Critical Hit Chance", a damage line per
//! element, "Spirit", "Unidentified (Tier 4)".

#[derive(Debug, Default, Clone)]
pub struct Item {
    pub class: String,
    pub rarity: String,
    /// Unique/rare name; `None` for items with only a base type line
    /// (normal/magic items, currency, gems, unidentified uniques).
    pub name: Option<String>,
    pub base: String,
    pub corrupted: bool,
    /// An "Unidentified" line. (It's also left among `mods`, where it
    /// matches no trade stat, like "Corrupted".)
    pub unidentified: bool,
    pub gem_level: Option<u32>,
    /// "Level: 20 (Max)": the gem can't level further.
    pub gem_max_level: bool,
    pub quality: u32,
    /// Size of the largest linked socket group.
    pub links: u32,
    /// Number of sockets.
    pub sockets: u32,
    pub map_tier: Option<u32>,
    /// "Area Level: 70": PoE2's Barya and Inscribed Ultimatums (and PoE1's
    /// Inscribed Ultimatums, also in `ultimatum`).
    pub area_level: Option<u32>,
    pub stack_size: Option<u32>,
    pub item_level: Option<u32>,
    /// "Memory Strands: 72" on weapons, armour and jewellery.
    pub memory_strands: Option<u32>,
    /// "Stored Experience: 750,000,000" on a Facetor's Lens.
    pub stored_experience: Option<u64>,
    /// A Mercenary Warrant's build ("Chaplain of the Well"), level, and its
    /// skills and supports as the trade site words them ("Abyssal Spray",
    /// "Greater Pierce (Tier 3)").
    pub warrant: Option<Warrant>,
    /// An Inscribed Ultimatum's trial: what it asks and gives.
    pub ultimatum: Option<Ultimatum>,
    /// Lines after the "Item Level:" section: enchants, implicits, explicits,
    /// plus some non-mod lines that simply won't match any trade stat.
    /// Roll ranges from advanced copy are stripped.
    pub mods: Vec<ModLine>,
    /// Advanced copy marks each mod with a `{ … Modifier … }` header, so
    /// mods[i].headed tells real mods from other text.
    pub advanced: bool,
    /// Map-ish properties in display order, e.g. ("Item Quantity", "+85%").
    pub map_props: Vec<(String, String)>,
    /// "Reward: Foil Mageblood" on a Valdo map.
    pub reward: Option<String>,
    /// "Map Area: Desert Spring" on a Scrying Orb.
    pub map_area: Option<String>,
    /// A Chronicle of Atzoatl's "Open Rooms:", as listed ("Toxic Grove
    /// (Tier 3)", "Halls"). Its obstructed rooms aren't in the temple.
    pub open_rooms: Vec<String>,
    /// Weapon properties: average damage per hit by type, attacks per second.
    pub physical_damage: Option<f64>,
    pub elemental_damage: f64,
    pub chaos_damage: f64,
    pub attacks_per_second: Option<f64>,
    /// "Critical Strike Chance: 6.50%" (PoE2: "Critical Hit Chance"), in
    /// percent.
    pub critical_chance: Option<f64>,
    /// PoE2: "Spirit: 152" on sceptres.
    pub spirit: Option<f64>,
    /// PoE2: rune (augment) sockets, "Sockets: S S" (they have no links).
    pub rune_sockets: u32,
    /// PoE2: "Unidentified (Tier 4)", the item's mod tier when identified.
    pub unidentified_tier: Option<u32>,
    /// "Fractured Item", "Synthesised Item", "Mirrored" lines.
    pub fractured_item: bool,
    pub synthesised: bool,
    pub mirrored: bool,
    /// A gem's "Imbued" line, and its built-in support as the line words it
    /// ("Supported by Level 1 Lifetap", the zero-width space dropped).
    pub imbued: bool,
    pub imbued_support: Option<String>,
    /// Influences from "Shaper Item"-style lines, as trade keys ("shaper").
    pub influences: Vec<&'static str>,
    /// "Searing Exarch Item" / "Eater of Worlds Item": an eldritch implicit,
    /// with its tier (Lesser 1 … Perfect 6) when advanced copy names it.
    pub searing: Option<Option<u32>>,
    pub tangled: Option<Option<u32>>,
    /// Armour properties as shown (with the item's quality).
    pub armour: Option<f64>,
    pub evasion: Option<f64>,
    pub energy_shield: Option<f64>,
    pub ward: Option<f64>,
    /// "Chance to Block: 26%" on shields, in percent.
    pub block: Option<f64>,
}

/// Influence lines and their trade site names.
const INFLUENCES: &[(&str, &str)] = &[
    ("Shaper Item", "shaper"),
    ("Elder Item", "elder"),
    ("Crusader Item", "crusader"),
    ("Redeemer Item", "redeemer"),
    ("Hunter Item", "hunter"),
    ("Warlord Item", "warlord"),
];

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ModKind {
    Explicit,
    Implicit,
    Crafted,
    Fractured,
    Enchant,
    /// PoE2: from a socketed rune or soul core, "(rune)" or "(added rune)".
    Rune,
    /// PoE2: desecrated ("{ Desecrated Prefix Modifier … }", "(desecrated)").
    Desecrated,
    /// A veiled affix ("Veiled Prefix"). Advanced copy names it in its
    /// header (`{ Prefix Modifier "Catarina's Veiled" }`), and the trade site
    /// has a veiled stat by that name, so its text is the name. Plain copy's
    /// "Veiled Prefix" names no stat.
    Veiled,
}

impl ModKind {
    /// The trade API's stat group id.
    pub fn trade_group(self) -> &'static str {
        match self {
            ModKind::Explicit => "explicit",
            ModKind::Implicit => "implicit",
            ModKind::Crafted => "crafted",
            ModKind::Fractured => "fractured",
            ModKind::Enchant => "enchant",
            ModKind::Rune => "rune",
            ModKind::Desecrated => "desecrated",
            ModKind::Veiled => "veiled",
        }
    }
}

/// Which eldritch altar an implicit came from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Eldritch {
    /// The Searing Exarch.
    Exarch,
    /// The Eater of Worlds.
    Eater,
}

#[derive(Debug, Clone)]
pub struct ModLine {
    pub kind: ModKind,
    /// The mod text without its "(implicit)"-style marker.
    pub text: String,
    /// Came after a `{ … Modifier … }` header (advanced copy only).
    pub headed: bool,
    /// For each number in `text`, in order: its tier's roll range, if the
    /// text came from advanced copy.
    pub ranges: Vec<Option<(f64, f64)>>,
    /// The affix tier from its advanced-copy header ("(Tier: 3)"); 1 is best.
    pub tier: Option<u32>,
    /// An eldritch implicit's altar, from its advanced-copy header.
    pub eldritch: Option<Eldritch>,
    /// An implicit a Vaal Orb put there, from its advanced-copy header
    /// (`{ Corruption Implicit Modifier — Caster, Curse }`).
    pub corruption: bool,
    /// The mod's tags from its advanced-copy header ("Life", "Defences").
    pub tags: Vec<String>,
    /// How much quality raises the mod, from its advanced-copy header ("— 20%
    /// Increased": a catalyst on jewellery). `text` and `ranges` already
    /// include it: they're what the game shows and the trade site indexes.
    pub increased: Option<u32>,
    /// Lines with the same group come from one advanced-copy header, or
    /// one section of plain copy. The game wraps a long mod onto two lines
    /// ("…Ailments for" / "each type of Elemental Ailment on Enemy"), which
    /// come as two lines of one group.
    pub group: usize,
}

/// `{ Prefix Modifier "Virile" (Tier: 3) — Life }` -> 3. Crafted mods have
/// a "(Rank: n)" instead, which isn't a tier.
fn header_tier(header: &str) -> Option<u32> {
    let rest = &header[header.find("(Tier: ")? + "(Tier: ".len()..];
    rest[..rest.find(')')?].trim().parse().ok()
}

/// `{ Prefix Modifier "Virile" (Tier: 3) — Life, Defences }` -> (["Life",
/// "Defences"], None). A catalysed mod's header ends in its increase:
/// `{ Unique Modifier — Damage, Elemental  — 20% Increased }` -> (["Damage",
/// "Elemental"], Some(20)). A header without tags or increase has no " — ".
fn header_tags(header: &str) -> (Vec<String>, Option<u32>) {
    let Some(inner) = header.strip_prefix("{ ").and_then(|h| h.strip_suffix(" }")) else { return (Vec::new(), None) };
    let mut tags = Vec::new();
    let mut increased = None;
    for part in inner.split('\u{2014}').skip(1).map(str::trim) {
        match part.strip_suffix("% Increased").and_then(|n| n.parse().ok()) {
            Some(n) => increased = Some(n),
            None => tags.extend(part.split(',').map(|t| t.trim().to_string()).filter(|t| !t.is_empty())),
        }
    }
    (tags, increased)
}

/// A catalysed mod's numbers as the game shows them: each raised by `pct`%
/// and truncated, like the game (34 at 20% is 40.8, shown as 40). The roll
/// ranges are raised the same way. Numbers without a range aren't touched.
fn apply_increase(text: &str, ranges: &mut [Option<(f64, f64)>], pct: u32) -> String {
    let raise = |v: f64, decimals: bool| {
        let scale = if decimals { 100.0 } else { 1.0 };
        (v * (100.0 + f64::from(pct)) / 100.0 * scale + 1e-9).trunc() / scale
    };
    let chars: Vec<char> = text.chars().collect();
    let mut out = String::with_capacity(text.len());
    let mut n = 0;
    let mut i = 0;
    while i < chars.len() {
        if !chars[i].is_ascii_digit() {
            out.push(chars[i]);
            i += 1;
            continue;
        }
        let start = i;
        while i < chars.len()
            && (chars[i].is_ascii_digit() || (chars[i] == '.' && chars.get(i + 1).is_some_and(|c| c.is_ascii_digit())))
        {
            i += 1;
        }
        let num: String = chars[start..i].iter().collect();
        let decimals = num.contains('.');
        match (ranges.get_mut(n), num.parse::<f64>()) {
            (Some(Some((lo, hi))), Ok(v)) => {
                (*lo, *hi) = (raise(*lo, decimals), raise(*hi, decimals));
                out.push_str(&crate::trade::trim_number(raise(v, decimals)));
            }
            _ => out.push_str(&num),
        }
        n += 1;
    }
    out
}

/// `{ Searing Exarch Implicit Modifier (Grand) — … }` -> (Exarch, Some(3)).
/// The tier is None if the header names one we don't know.
fn eldritch_header(header: &str) -> Option<(Eldritch, Option<u32>)> {
    let eldritch = if header.starts_with("{ Searing Exarch Implicit Modifier") {
        Eldritch::Exarch
    } else if header.starts_with("{ Eater of Worlds Implicit Modifier") {
        Eldritch::Eater
    } else {
        return None;
    };
    let tiers = ["Lesser", "Greater", "Grand", "Exceptional", "Exquisite", "Perfect"];
    let tier = tiers.iter().position(|t| header.contains(&format!("({t})"))).map(|t| t as u32 + 1);
    Some((eldritch, tier))
}

/// Advanced copy marks some mods' kind in their header only: fractured and
/// crafted ones (`{ Fractured Prefix Modifier "Fecund" (Tier: 2) — Life }`),
/// and implicits, eldritch ones included (`{ Searing Exarch Implicit
/// Modifier (Lesser) }`), not with a "(fractured)", "(crafted)" or
/// "(implicit)" after the mod as plain Ctrl+C does.
fn kind_from_header(header: &str) -> Option<ModKind> {
    if header.starts_with("{ Fractured ") {
        Some(ModKind::Fractured)
    } else if header.starts_with("{ Desecrated ") {
        Some(ModKind::Desecrated)
    } else if header.starts_with("{ Master Crafted ") || header.starts_with("{ Crafted ") {
        Some(ModKind::Crafted)
    } else if header.contains("Implicit Modifier") {
        Some(ModKind::Implicit)
    } else {
        None
    }
}

pub(crate) fn mod_line(line: &str) -> ModLine {
    const MARKERS: &[(&str, ModKind)] = &[
        (" (implicit)", ModKind::Implicit),
        (" (crafted)", ModKind::Crafted),
        (" (fractured)", ModKind::Fractured),
        (" (enchant)", ModKind::Enchant),
        (" (rune)", ModKind::Rune),
        (" (added rune)", ModKind::Rune),
        (" (desecrated)", ModKind::Desecrated),
    ];
    for (marker, kind) in MARKERS {
        if let Some(text) = line.strip_suffix(marker) {
            return ModLine {
                kind: *kind,
                text: text.to_string(),
                headed: false,
                ranges: Vec::new(),
                tier: None,
                eldritch: None,
                corruption: false,
                tags: Vec::new(),
                increased: None,
                group: 0,
            };
        }
    }
    ModLine {
        kind: ModKind::Explicit,
        text: line.to_string(),
        headed: false,
        ranges: Vec::new(),
        tier: None,
        eldritch: None,
        corruption: false,
        tags: Vec::new(),
        increased: None,
        group: 0,
    }
}

/// Map properties shown in the map check, in this order.
const MAP_PROPS: &[&str] = &[
    "Item Quantity",
    // Newer maps show this where they used to show item quantity.
    "Atlas Drops",
    "Item Rarity",
    "Monster Pack Size",
    "More Currency",
    "More Scarabs",
    "More Maps",
    "More Divination Cards",
    // PoE2's waystones.
    "Revives Available",
    "Pack Size",
    "Magic Monsters",
    "Rare Monsters",
    "Waystone Drop Chance",
    "Gold Found",
    "Quality",
];

/// Advanced copy appends the roll range to each number: "+60(55-69)" and
/// "+25(20-30)%" become "+60" and "+25%". Other parentheses are kept.
fn strip_roll_ranges(line: &str) -> String {
    split_roll_ranges(line).0
}

/// The text without roll ranges, and for each number in it, in order, the
/// range that followed it (as a positive range for "-12(-12--9)").
fn split_roll_ranges(line: &str) -> (String, Vec<Option<(f64, f64)>>) {
    let chars: Vec<char> = line.chars().collect();
    let mut out = String::with_capacity(line.len());
    let mut ranges = Vec::new();
    let mut i = 0;
    while i < chars.len() {
        if !chars[i].is_ascii_digit() {
            out.push(chars[i]);
            i += 1;
            continue;
        }
        let start = i;
        while i < chars.len()
            && (chars[i].is_ascii_digit() || (chars[i] == '.' && chars.get(i + 1).is_some_and(|c| c.is_ascii_digit())))
        {
            i += 1;
        }
        out.extend(&chars[start..i]);
        let negative = start > 0 && chars[start - 1] == '-';
        let mut range = None;
        if chars.get(i) == Some(&'(')
            && let Some(len) = chars[i + 1..].iter().position(|&c| c == ')')
        {
            let inner: String = chars[i + 1..i + 1 + len].iter().collect();
            if let Some((a, b)) = parse_range(&inner) {
                range = Some(if negative {
                    let (a, b) = (a.abs(), b.abs());
                    (a.min(b), a.max(b))
                } else {
                    (a, b)
                });
                i += len + 2;
            }
        }
        ranges.push(range);
    }
    (out, ranges)
}

/// "55-69", "0.6-1", "-12--9", or a fixed "18".
fn parse_range(inner: &str) -> Option<(f64, f64)> {
    if !inner.chars().all(|c| c.is_ascii_digit() || c == '.' || c == '-') || !inner.chars().any(|c| c.is_ascii_digit())
    {
        return None;
    }
    let bytes = inner.as_bytes();
    for k in 1..bytes.len() {
        if bytes[k] == b'-' && bytes[k - 1].is_ascii_digit() {
            let (a, b): (f64, f64) = (inner[..k].parse().ok()?, inner[k + 1..].parse().ok()?);
            return Some((a.min(b), a.max(b)));
        }
    }
    let v: f64 = inner.parse().ok()?;
    Some((v, v))
}

/// "45-120 (augmented)" or "10-20 (augmented), 5-50 (augmented)": the sum of
/// each range's average. PoE2 names the element: "27-36 (fire)".
fn average_damage(value: &str) -> f64 {
    value
        .split(", ")
        .filter_map(|part| {
            let part = part.split(" (").next().unwrap_or(part);
            let (a, b) = part.split_once('-')?;
            Some((a.trim().parse::<f64>().ok()? + b.trim().parse::<f64>().ok()?) / 2.0)
        })
        .sum()
}

/// Invisible characters the game puts in some lines: a zero-width space in
/// "Supported by Level 20 \u{200b}Cast on Melee Kill Support".
const INVISIBLE: [char; 5] = ['\u{200b}', '\u{200c}', '\u{200d}', '\u{2060}', '\u{feff}'];

pub fn parse(text: &str) -> Option<Item> {
    let visible: String;
    let text = if text.contains(INVISIBLE) {
        visible = text.replace(INVISIBLE, "");
        &visible
    } else {
        text
    };
    let mut sections: Vec<Vec<&str>> = vec![Vec::new()];
    for line in text.lines() {
        let line = line.trim_end_matches('\r');
        if line == "--------" {
            sections.push(Vec::new());
        } else if !line.is_empty() {
            sections.last_mut().unwrap().push(line);
        }
    }

    let mut item = Item::default();
    let mut names = Vec::new();
    for line in &sections[0] {
        if let Some(v) = line.strip_prefix("Item Class: ") {
            item.class = v.to_string();
        } else if let Some(v) = line.strip_prefix("Rarity: ") {
            item.rarity = v.to_string();
        } else {
            names.push(*line);
        }
    }
    match names.as_slice() {
        [base] => item.base = base.to_string(),
        [name, base] => {
            item.name = Some(name.to_string());
            item.base = base.to_string();
        }
        _ => return None,
    }
    // A synthesised item's base line reads "Synthesised Legion Gloves"; the
    // trade site and poe.ninja know the base as "Legion Gloves", with
    // synthesised as a filter of its own.
    if let Some(base) = item.base.strip_prefix("Synthesised ") {
        item.base = base.to_string();
        item.synthesised = true;
    }
    // Some items have no rarity (Viscera limbs), but every item has a class.
    if item.rarity.is_empty() && item.class.is_empty() {
        return None;
    }

    let mut after_item_level = false;
    // Magic items' affix names from advanced copy, to find their base.
    let mut affixes: Vec<(bool, String)> = Vec::new();
    let mut group = 0;
    for section in sections.iter().skip(1) {
        group += 1;
        if after_item_level {
            // In advanced copy every mod has a "{ … }" header, so a later
            // section without one is flavour text or a note ("Take this to
            // the Wickerman…") — unless its lines carry a kind marker like
            // "(enchant)", which some mods show instead.
            let has_header = section.iter().any(|l| l.starts_with("{ ") && l.ends_with(" }"));
            if item.advanced && !has_header && section.iter().all(|l| mod_line(l).kind == ModKind::Explicit) {
                continue;
            }
            let mut headed = false;
            let mut tier = None;
            let mut header_kind = None;
            let mut eldritch = None;
            let mut corruption = false;
            let mut tags = Vec::new();
            let mut increased = None;
            let mut affix = None;
            for line in section {
                // A property, wherever the game puts it. PoE2's granted
                // skills come in a section of their own among the mods.
                if line.starts_with("Memory Strands: ")
                    || line.starts_with("Grants Skill: ")
                    || *line == "Searing Exarch Item"
                    || *line == "Eater of Worlds Item"
                {
                    continue;
                }
                if line.starts_with("{ ") && line.ends_with(" }") {
                    item.advanced = true;
                    headed = true;
                    group += 1;
                    tier = header_tier(line);
                    header_kind = kind_from_header(line);
                    let header = eldritch_header(line);
                    eldritch = header.map(|(e, _)| e);
                    corruption = line.starts_with("{ Corruption Implicit Modifier");
                    (tags, increased) = header_tags(line);
                    match header {
                        Some((Eldritch::Exarch, t)) => item.searing = Some(t),
                        Some((Eldritch::Eater, t)) => item.tangled = Some(t),
                        None => {}
                    }
                    affix = header_affix(line);
                    if let Some(affix) = &affix {
                        affixes.push(affix.clone());
                    }
                    continue;
                }
                // Advanced copy's reminder text, e.g. "(Ignited enemies take…)".
                if item.advanced && line.starts_with('(') && line.ends_with(')') {
                    continue;
                }
                // Advanced copy notes mods that quality doesn't scale.
                let unscalable = line.ends_with(" — Unscalable Value");
                let line = line.trim_end_matches(" — Unscalable Value");
                let (text, mut ranges) = split_roll_ranges(line);
                let mut m = mod_line(&text);
                if m.kind == ModKind::Explicit && (m.text == "Veiled Prefix" || m.text == "Veiled Suffix") {
                    m.kind = ModKind::Veiled;
                    if let Some((_, name)) = affix.as_ref().filter(|_| headed) {
                        m.text = name.clone();
                    }
                }
                // Under a header every number that rolls shows its range, so
                // one without is fixed ("target 1 additional nearby Enemy").
                if headed {
                    let (_, values) = crate::trade::templatize(&text);
                    if values.len() == ranges.len() {
                        for (range, v) in ranges.iter_mut().zip(values) {
                            range.get_or_insert((v, v));
                        }
                    }
                }
                let increased = increased.filter(|_| !unscalable);
                if let Some(pct) = increased {
                    m.text = apply_increase(&m.text, &mut ranges, pct);
                }
                if m.kind == ModKind::Explicit
                    && let Some(kind) = header_kind
                {
                    m.kind = kind;
                }
                m.headed = headed;
                m.ranges = ranges;
                m.tier = tier;
                m.eldritch = eldritch;
                m.corruption = corruption;
                m.tags = tags.clone();
                m.increased = increased;
                m.group = group;
                item.mods.push(m);
            }
        } else if let Some(v) = section.iter().find_map(|l| l.strip_prefix("Item Level: ")) {
            item.item_level = leading_number(v);
            after_item_level = true;
        }
    }

    // The Requirements section lists what the character needs ("Level: 68"),
    // not the item's own properties, so a gem's level comes only from above it.
    let properties = sections.iter().skip(1).filter(|s| s.first() != Some(&"Requirements:"));
    for line in properties.flatten() {
        if *line == "Corrupted" {
            item.corrupted = true;
        } else if *line == "Unidentified" {
            item.unidentified = true;
        } else if let Some(v) = line.strip_prefix("Unidentified (Tier ") {
            item.unidentified = true;
            item.unidentified_tier = leading_number(v);
        } else if *line == "Twice Corrupted" {
            item.corrupted = true;
        } else if *line == "Fractured Item" {
            item.fractured_item = true;
        } else if *line == "Synthesised Item" {
            item.synthesised = true;
        } else if *line == "Mirrored" {
            item.mirrored = true;
        } else if *line == "Imbued" {
            item.imbued = true;
        } else if item.rarity == "Gem" && line.starts_with("Supported by Level ") {
            // An imbued gem's built-in support. Other items word theirs
            // "Socketed Gems are Supported by …".
            item.imbued_support = Some(line.to_string());
        } else if *line == "Searing Exarch Item" {
            item.searing.get_or_insert(None);
        } else if *line == "Eater of Worlds Item" {
            item.tangled.get_or_insert(None);
        } else if let Some(&(_, key)) = INFLUENCES.iter().find(|(text, _)| text == line) {
            item.influences.push(key);
        } else if let Some(v) = line.strip_prefix("Level: ") {
            // Only gems have a bare "Level:" line ("Level: 20 (Max)").
            if item.rarity == "Gem" {
                item.gem_level = leading_number(v);
                item.gem_max_level = v.contains("(Max)");
            }
        } else if let Some(v) = line.strip_prefix("Quality: ") {
            item.quality = leading_number(v).unwrap_or(0);
        } else if let Some(v) = line.strip_prefix("Sockets: ")
            && v.split_whitespace().all(|s| s == "S")
        {
            // PoE2's rune sockets: no colours, no links.
            item.rune_sockets = v.split_whitespace().count() as u32;
        } else if let Some(v) = line.strip_prefix("Sockets: ") {
            item.links = largest_link_group(v);
            item.sockets = v.split(|c: char| c == '-' || c.is_whitespace()).filter(|s| !s.is_empty()).count() as u32;
        } else if let Some(v) = line.strip_prefix("Map Tier: ").or_else(|| line.strip_prefix("Waystone Tier: ")) {
            item.map_tier = leading_number(v);
        } else if let Some(v) = line.strip_prefix("Area Level: ") {
            item.area_level = leading_number(v);
        } else if let Some(v) = line.strip_prefix("Memory Strands: ") {
            item.memory_strands = leading_number(v);
        } else if let Some(v) = line.strip_prefix("Stack Size: ") {
            item.stack_size = leading_number(v);
        } else if let Some(v) = line.strip_prefix("Stored Experience: ") {
            let digits: String =
                v.chars().take_while(|c| c.is_ascii_digit() || *c == ',').filter(|c| *c != ',').collect();
            item.stored_experience = digits.parse().ok();
        } else if let Some(v) = line.strip_prefix("Physical Damage: ") {
            item.physical_damage = Some(average_damage(v));
        } else if let Some(v) = line
            .strip_prefix("Elemental Damage: ")
            .or_else(|| line.strip_prefix("Fire Damage: "))
            .or_else(|| line.strip_prefix("Cold Damage: "))
            .or_else(|| line.strip_prefix("Lightning Damage: "))
        {
            item.elemental_damage += average_damage(v);
        } else if let Some(v) = line.strip_prefix("Chaos Damage: ") {
            item.chaos_damage = average_damage(v);
        } else if let Some(v) = line.strip_prefix("Attacks per Second: ") {
            item.attacks_per_second = v.trim_end_matches(" (augmented)").parse().ok();
        } else if let Some(v) = line.strip_prefix("Armour: ") {
            item.armour = property_number(v);
        } else if let Some(v) = line.strip_prefix("Evasion Rating: ") {
            item.evasion = property_number(v);
        } else if let Some(v) = line.strip_prefix("Energy Shield: ") {
            item.energy_shield = property_number(v);
        } else if let Some(v) = line.strip_prefix("Ward: ") {
            item.ward = property_number(v);
        } else if let Some(v) = line.strip_prefix("Chance to Block: ").or_else(|| line.strip_prefix("Block chance: ")) {
            item.block = property_number(v);
        } else if let Some(v) =
            line.strip_prefix("Critical Strike Chance: ").or_else(|| line.strip_prefix("Critical Hit Chance: "))
        {
            item.critical_chance = v.trim_end_matches(" (augmented)").trim_end_matches('%').parse().ok();
        } else if let Some(v) = line.strip_prefix("Spirit: ") {
            item.spirit = property_number(v);
        } else if let Some(v) = line.strip_prefix("Reward: ") {
            item.reward = Some(v.to_string());
        } else if let Some(v) = line.strip_prefix("Map Area: ") {
            item.map_area = Some(v.to_string());
        }
        if let Some((label, value)) = line.split_once(": ")
            && MAP_PROPS.contains(&label)
        {
            let value = strip_roll_ranges(value.trim_end_matches(" (augmented)"));
            item.map_props.push((label.to_string(), value));
        }
    }
    item.warrant = warrant(&item, &sections);
    item.ultimatum = ultimatum(&item, &sections);
    if let Some(section) = sections.iter().find(|s| s.first() == Some(&"Open Rooms:")) {
        let rooms = section[1..].iter().take_while(|l| **l != "Obstructed Rooms:");
        item.open_rooms = rooms.map(|l| l.to_string()).collect();
    }
    // PoE2's waystones name their tier in the base: "Waystone (Tier 14)".
    if item.map_tier.is_none()
        && item.class == "Waystones"
        && let Some(rest) = item.base.rsplit_once("(Tier ").map(|(_, r)| r)
    {
        item.map_tier = leading_number(rest);
    }
    // A magic item's one name line is its base with the affixes around it
    // ("Fecund Paladin Crown of the Genius"); advanced copy names them.
    if item.rarity == "Magic" && item.name.is_none() && !affixes.is_empty() {
        let mut base = item.base.as_str();
        for (prefix, affix) in &affixes {
            base = if *prefix {
                base.strip_prefix(affix.as_str()).and_then(|b| b.strip_prefix(' ')).unwrap_or(base)
            } else {
                base.strip_suffix(affix.as_str()).and_then(|b| b.strip_suffix(' ')).unwrap_or(base)
            };
        }
        let base = base.strip_prefix("Synthesised ").unwrap_or(base).to_string();
        if base != item.base {
            item.name = Some(std::mem::replace(&mut item.base, base));
        }
    }
    Some(item)
}

/// The item's page on the wiki: a unique's own (Foulborn ones share their
/// original's), else its base's ("Superior", a blighted map's prefix and a
/// waystone's tier left off, as the wiki has one page for them all).
pub fn wiki_title(item: &Item) -> String {
    if item.rarity == "Unique"
        && let Some(name) = &item.name
    {
        return name.strip_prefix("Foulborn ").unwrap_or(name).to_string();
    }
    let mut base = item.base.as_str();
    for prefix in ["Superior ", "Blighted ", "Blight-ravaged "] {
        base = base.strip_prefix(prefix).unwrap_or(base);
    }
    if let Some((rest, tier)) = base.rsplit_once(" (Tier ")
        && tier.ends_with(')')
    {
        base = rest;
    }
    base.to_string()
}

/// `{ Prefix Modifier "Fecund" (Tier: 2) — Life }` -> (true, "Fecund");
/// suffixes give false. Unnamed (implicit, unique) headers give None.
fn header_affix(header: &str) -> Option<(bool, String)> {
    let prefix = header.contains("Prefix Modifier \"");
    if !prefix && !header.contains("Suffix Modifier \"") {
        return None;
    }
    let start = header.find('"')? + 1;
    let len = header[start..].find('"')?;
    Some((prefix, header[start..start + len].to_string()))
}

/// First run of digits, ignoring a leading '+' and thousands separators:
/// "+20% (augmented)" -> 20, "1,234/5,000" -> 1234, "20 (Max)" -> 20.
fn leading_number(s: &str) -> Option<u32> {
    let digits: String = s
        .trim_start_matches('+')
        .chars()
        .take_while(|c| c.is_ascii_digit() || *c == ',')
        .filter(|c| *c != ',')
        .collect();
    digits.parse().ok()
}

/// "R-R-G B-B" -> 3: groups are space-separated, links are dashes.
/// "553 (augmented)", "26%" -> the number.
fn property_number(v: &str) -> Option<f64> {
    v.split_whitespace().next()?.trim_end_matches('%').parse().ok()
}

fn largest_link_group(sockets: &str) -> u32 {
    sockets.split_whitespace().map(|group| group.matches('-').count() as u32 + 1).max().unwrap_or(0)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// PoE2 items copied with Ctrl+Alt+C (fixtures/poe2/items).
    fn poe2(name: &str) -> Item {
        let path = format!("{}/fixtures/poe2/items/{name}.txt", env!("CARGO_MANIFEST_DIR"));
        parse(&std::fs::read_to_string(&path).unwrap()).unwrap_or_else(|| panic!("{name} didn't parse"))
    }

    /// An imbued gem as Ctrl+C copies it: a zero-width space before the
    /// support's name, as in the trade site's copy of a listing.
    pub(crate) const AUTOEXERTION: &str = "Item Class: Skill Gems\nRarity: Gem\nAutoexertion\n--------\n\
        Warcry, Trigger, Spell\nLevel: 1\nCooldown Time: 0.60 sec\nCast Time: Instant\nQuality: +18% (augmented)\n\
        --------\nRequirements:\nLevel: 24\nStr: 58\n--------\n\
        Reserves mana based on the supported warcries to cause those warcries to be repeatedly triggered.\n\
        --------\nSupported Warcries will Trigger when their Cooldown is over\n\
        This Skill's Mana Reservation is the total of the Mana Reservations of Supported Skills, and cannot be \
        further modified\n--------\nAutoexertion Support\n--------\nReservation Override: 20% Mana\n\
        Cooldown Time: 0.20 sec\n--------\n\
        Supports warcry skills. Cannot support retaliation skills or modify the skills of minions.\n--------\n\
        Supported Warcries are Triggered when their Cooldowns are over\nSupported Skills' Base Mana Cost is 10\n\
        Supported Warcries do not grant Buffs or Charges to You or Allies\n\nAdditional Effects From Quality:\n\
        Supported Skills have +9(0-10)% increased Cooldown Recovery Rate\n--------\nExperience: 1/118,383\n\
        --------\nSupported by Level 1 \u{200b}Lifetap\n--------\n\
        Place into an item socket to gain this skill. Right click to remove from a socket.\n--------\n\
        Corrupted\n--------\nImbued\n";

    #[test]
    fn imbued_gem() {
        let gem = parse(AUTOEXERTION).unwrap();
        assert_eq!((gem.base.as_str(), gem.gem_level, gem.quality), ("Autoexertion", Some(1), 18));
        assert!(gem.imbued && gem.corrupted);
        assert_eq!(gem.imbued_support.as_deref(), Some("Supported by Level 1 Lifetap"));
        let plain = parse("Item Class: Skill Gems\nRarity: Gem\nArc\n--------\nLevel: 20\n").unwrap();
        assert!(!plain.imbued && plain.imbued_support.is_none());
    }

    fn kinds(item: &Item, kind: ModKind) -> Vec<&str> {
        item.mods.iter().filter(|m| m.kind == kind).map(|m| m.text.as_str()).collect()
    }

    #[test]
    fn poe2_weapon() {
        let bow = poe2("bow-runes-desecrated-crafted");
        assert_eq!((bow.class.as_str(), bow.base.as_str()), ("Bows", "Obliterator Bow"));
        assert_eq!(bow.critical_chance, Some(8.45));
        assert_eq!(bow.attacks_per_second, Some(1.27));
        assert_eq!(bow.physical_damage, Some(411.0));
        // "Fire Damage: 47-92 (fire)": a line per element.
        assert_eq!(bow.elemental_damage, 69.5);
        assert_eq!((bow.rune_sockets, bow.sockets, bow.links), (3, 0, 0));
        assert_eq!(bow.item_level, Some(80));
        assert!(bow.corrupted);
        assert_eq!(
            kinds(&bow, ModKind::Rune),
            ["38% increased Physical Damage", "Bow Attacks fire an additional Arrow"]
        );
        assert_eq!(kinds(&bow, ModKind::Desecrated), ["Adds 21 to 39 Physical Damage"]);
        assert_eq!(kinds(&bow, ModKind::Crafted), ["+3.45% to Critical Hit Chance"]);
        assert_eq!(kinds(&bow, ModKind::Implicit), ["50% reduced Projectile Range"]);
        let cruel = bow.mods.iter().find(|m| m.text == "151% increased Physical Damage").unwrap();
        assert_eq!((cruel.tier, cruel.ranges.clone()), (Some(3), vec![Some((135.0, 154.0))]));

        let elemental = poe2("bow-rare-elemental");
        // "Elemental Damage: 27-36 (fire), 9-13 (cold), 5-82 (lightning)"
        assert_eq!(elemental.elemental_damage, 31.5 + 11.0 + 43.5);
        assert_eq!(elemental.critical_chance, Some(5.0));

        let crossbow = poe2("crossbow-every-mod-kind");
        assert_eq!(crossbow.elemental_damage, 141.5);
        assert!(crossbow.mods.iter().all(|m| !m.text.starts_with("Grants Skill")), "{:?}", crossbow.mods);
        assert_eq!(kinds(&crossbow, ModKind::Enchant), ["45% increased Elemental Damage with Attacks"]);
        assert_eq!(kinds(&crossbow, ModKind::Fractured), ["Adds 10 to 273 Lightning Damage"]);
        assert!(crossbow.fractured_item && crossbow.corrupted);
    }

    #[test]
    fn poe2_armour_and_jewellery() {
        let chest = poe2("body-armour-runes-sockets");
        assert_eq!((chest.armour, chest.quality, chest.rune_sockets), (Some(3075.0), 20, 3));
        assert_eq!(kinds(&chest, ModKind::Rune), ["54% increased Armour, Evasion and Energy Shield"]);
        assert_eq!(kinds(&chest, ModKind::Desecrated), ["+256 to Armour"]);
        // The note isn't a mod.
        assert!(chest.mods.iter().all(|m| !m.text.starts_with("Note:")));

        let amulet = poe2("amulet-desecrated-enchant");
        assert_eq!(kinds(&amulet, ModKind::Desecrated), ["+17% to Fire and Chaos Resistances"]);
        assert_eq!(kinds(&amulet, ModKind::Fractured), ["+37% to Cold Resistance"]);
        assert_eq!(kinds(&amulet, ModKind::Enchant), ["Allocates Cooked"]);

        let sceptre = poe2("sceptre-spirit");
        assert_eq!((sceptre.spirit, sceptre.rune_sockets), (Some(152.0), 1));
        assert!(sceptre.mods.iter().all(|m| !m.text.starts_with("Grants Skill")));

        let shield = poe2("shield-normal");
        assert_eq!((shield.block, shield.armour, shield.evasion), (Some(25.0), Some(71.0), Some(64.0)));

        let ring = poe2("ring-unidentified-tier");
        assert!(ring.unidentified);
        assert_eq!(ring.unidentified_tier, Some(4));

        let charm = poe2("charm-magic");
        assert_eq!((charm.base.as_str(), charm.quality), ("Silver Charm", 14));
    }

    #[test]
    fn poe2_currency_like() {
        let gem = poe2("uncut-skill-gem");
        assert_eq!((gem.rarity.as_str(), gem.base.as_str()), ("Currency", "Uncut Skill Gem (Level 19)"));
        let waystone = poe2("waystone-rare");
        assert_eq!((waystone.class.as_str(), waystone.base.as_str()), ("Waystones", "Waystone (Tier 14)"));
        assert_eq!(waystone.map_tier, Some(14));
        let props: Vec<(&str, &str)> = waystone.map_props.iter().map(|(l, v)| (l.as_str(), v.as_str())).collect();
        assert_eq!(
            props,
            [
                ("Revives Available", "2"),
                ("Pack Size", "+34%"),
                ("Rare Monsters", "+28%"),
                ("Waystone Drop Chance", "+75%")
            ]
        );
        assert_eq!(waystone.mods.len(), 5, "{:?}", waystone.mods);
    }

    #[test]
    fn unique_with_links() {
        let text = "Item Class: Body Armours\r\nRarity: Unique\r\nKaom's Heart\r\nGlorious Plate\r\n\
                    --------\r\nArmour: 553\r\n--------\r\nSockets: R-R-R-R-R-R \r\n--------\r\nItem Level: 85\r\n";
        let item = parse(text).unwrap();
        assert_eq!(item.name.as_deref(), Some("Kaom's Heart"));
        assert_eq!(item.base, "Glorious Plate");
        assert_eq!(item.links, 6);
    }

    #[test]
    fn synthesised_base() {
        // The trade site rejects "Synthesised Legion Gloves" as an unknown
        // base type; synthesised is its own filter.
        let text = "Item Class: Gloves\nRarity: Unique\nOffering to the Serpent\nSynthesised Legion Gloves\n\
                    --------\nArmour: 308\nEnergy Shield: 56\n--------\nItem Level: 85\n";
        let item = parse(text).unwrap();
        assert_eq!(item.name.as_deref(), Some("Offering to the Serpent"));
        assert_eq!(item.base, "Legion Gloves");
        assert!(item.synthesised);

        let text = "Item Class: Rings\nRarity: Rare\nDoom Loop\nSynthesised Sapphire Ring\n--------\n\
                    Item Level: 84\n--------\nSynthesised Item\n";
        let item = parse(text).unwrap();
        assert_eq!(item.base, "Sapphire Ring");
        assert!(item.synthesised);

        let text = "Item Class: Rings\nRarity: Normal\nSynthesised Sapphire Ring\n--------\nItem Level: 84\n";
        let item = parse(text).unwrap();
        assert_eq!((item.name, item.base.as_str(), item.synthesised), (None, "Sapphire Ring", true));
    }

    #[test]
    fn gem() {
        let text = "Item Class: Skill Gems\nRarity: Gem\nDischarge\n--------\nLevel: 20 (Max)\n\
                    Quality: +20% (augmented)\n--------\nCorrupted\n";
        let item = parse(text).unwrap();
        assert_eq!(item.base, "Discharge");
        assert_eq!(item.gem_level, Some(20));
        assert_eq!(item.quality, 20);
        assert!(item.corrupted);
    }

    #[test]
    fn gem_level_ignores_requirements() {
        let text = "Item Class: Skill Gems\nRarity: Gem\nMolten Shell\n--------\n\
                    Spell, AoE, Duration, Fire, Physical, Guard\nLevel: 19\nCost: 12 Mana\n--------\n\
                    Requirements:\nLevel: 68\nStr: 151\n--------\nExperience: 66,335,536/212,023,122\n";
        let item = parse(text).unwrap();
        assert_eq!(item.gem_level, Some(19));
        assert!(!item.gem_max_level);
    }

    #[test]
    fn currency_stack() {
        let text = "Item Class: Stackable Currency\nRarity: Currency\nChaos Orb\n--------\nStack Size: 1,234/5,000\n";
        let item = parse(text).unwrap();
        assert_eq!(item.base, "Chaos Orb");
        assert_eq!(item.stack_size, Some(1234));
    }

    #[test]
    fn stored_experience() {
        let text = "Item Class: Stackable Currency\nRarity: Currency\nFacetor's Lens\n--------\n\
                    Stored Experience: 750,000,000\n--------\n\
                    Adds stored experience to a gem, up to its maximum level\n";
        assert_eq!(parse(text).unwrap().stored_experience, Some(750_000_000));
    }

    #[test]
    fn inscribed_ultimatum() {
        let text = "Item Class: Misc Map Items\nRarity: Currency\nInscribed Ultimatum\n--------\n\
                    Challenge: Stand in the Stone Circles\nArea Level: 83\nRequires Sacrifice: Gifts from Above\nReward: Tremor Rod\n--------\n\
                    Choking Miasma\nBlistering Cold IV\nTotem of Costly Might\nLessened Reach\nEscalating Damage Taken\nOccasional Impotence\n10% increased Monster Damage\n30% more Monster Life\n";
        let item = parse(text).unwrap();
        assert_eq!(item.reward.as_deref(), Some("Tremor Rod"));
        let u = item.ultimatum.unwrap();
        assert_eq!(u.challenge.as_deref(), Some("Stand in the Stone Circles"));
        assert_eq!(u.area_level, Some(83));
        assert_eq!((u.sacrifice.as_deref(), u.count), (Some("Gifts from Above"), 1));
        assert_eq!(u.mods.first().map(String::as_str), Some("Choking Miasma"));
        assert_eq!(u.mods.len(), 8);

        let text = "Item Class: Misc Map Items\nRarity: Currency\nInscribed Ultimatum\n--------\n\
                    Challenge: Survive\nArea Level: 69\nRequires Sacrifice: Orb of Fusing x20\nReward: Doubles sacrificed Currency\n--------\n\
                    Stalking Ruin III\nLessened Reach\nBuffs Expire Faster\nEscalating Monster Speed\nDeadly Monsters\n";
        let u = parse(text).unwrap().ultimatum.unwrap();
        assert_eq!((u.sacrifice.as_deref(), u.count), (Some("Orb of Fusing"), 20));
        assert!(
            parse("Item Class: Maps\nRarity: Normal\nMap (Tier 1)\n--------\nItem Level: 68\n")
                .unwrap()
                .ultimatum
                .is_none()
        );
    }

    #[test]
    fn rare_mods() {
        let text = "Item Class: Rings\nRarity: Rare\nDoom Loop\nSapphire Ring\n--------\n\
                    Requirements:\nLevel: 40\n--------\nItem Level: 84\n--------\n\
                    +25% to Cold Resistance (implicit)\n--------\n+60 to maximum Life\n\
                    +30% to Fire Resistance\n+12% to Cold Resistance (crafted)\n--------\nCorrupted\n";
        let item = parse(text).unwrap();
        assert_eq!(item.item_level, Some(84));
        let mods: Vec<_> = item.mods.iter().map(|m| (m.kind, m.text.as_str())).collect();
        assert_eq!(
            mods,
            vec![
                (ModKind::Implicit, "+25% to Cold Resistance"),
                (ModKind::Explicit, "+60 to maximum Life"),
                (ModKind::Explicit, "+30% to Fire Resistance"),
                (ModKind::Crafted, "+12% to Cold Resistance"),
                (ModKind::Explicit, "Corrupted"),
            ]
        );
    }

    #[test]
    fn advanced_copy() {
        let text = "Item Class: Rings\nRarity: Rare\nDoom Loop\nSapphire Ring\n--------\nItem Level: 84\n--------\n\
                    { Implicit Modifier — Elemental, Cold, Resistance }\n+25(20-30)% to Cold Resistance (implicit)\n--------\n\
                    { Prefix Modifier \"Virile\" (Tier: 3) — Life }\n+60(55-69) to maximum Life\n\
                    { Suffix Modifier \"of the Furnace\" (Tier: 4) — Elemental, Fire, Resistance }\n\
                    +30(30-35)% to Fire Resistance\n(Reminder text)\n";
        let item = parse(text).unwrap();
        assert!(item.advanced);
        let mods: Vec<_> = item.mods.iter().map(|m| (m.kind, m.text.as_str(), m.headed)).collect();
        assert_eq!(
            mods,
            vec![
                (ModKind::Implicit, "+25% to Cold Resistance", true),
                (ModKind::Explicit, "+60 to maximum Life", true),
                (ModKind::Explicit, "+30% to Fire Resistance", true),
            ]
        );
        let tiers: Vec<_> = item.mods.iter().map(|m| m.tier).collect();
        assert_eq!(tiers, vec![None, Some(3), Some(4)]);
        let tags: Vec<_> = item.mods.iter().map(|m| m.tags.join(",")).collect();
        assert_eq!(tags, vec!["Elemental,Cold,Resistance", "Life", "Elemental,Fire,Resistance"]);
    }

    #[test]
    fn unscalable_note() {
        let text = "Item Class: Maps\nRarity: Rare\nTorture Hustle\nMap (Tier 16)\n--------\nItem Level: 83\n--------\n\
                    { Prefix Modifier \"Elder\" }\nArea is influenced by The Elder — Unscalable Value\n";
        let item = parse(text).unwrap();
        assert_eq!(item.mods[0].text, "Area is influenced by The Elder");
    }

    /// The game hides a zero-width space in some support gem mods.
    #[test]
    fn zero_width_space() {
        let text = "Item Class: Two Hand Maces\r\nRarity: Rare\r\nCataclysm Grinder\r\nMeatgrinder\r\n--------\r\n\
                    Item Level: 86\r\n--------\r\n{ Prefix Modifier \"The Shaper's\" (Tier: 2) — Gem }\r\n\
                    Socketed Gems are Supported by Level 20 \u{200b}Cast on Melee Kill Support — Unscalable Value\r\n";
        let item = parse(text).unwrap();
        assert_eq!(item.mods[0].text, "Socketed Gems are Supported by Level 20 Cast on Melee Kill Support");
    }

    #[test]
    fn range_values() {
        let (text, ranges) = split_roll_ranges("Adds 5(3-6) to 10(9-11) Damage");
        assert_eq!(text, "Adds 5 to 10 Damage");
        assert_eq!(ranges, vec![Some((3.0, 6.0)), Some((9.0, 11.0))]);
        let (_, ranges) = split_roll_ranges("Players have -12(-12--9)% to all maximum Resistances");
        assert_eq!(ranges, vec![Some((9.0, 12.0))]);
        let (_, ranges) = split_roll_ranges("+1 to Level of Socketed Gems");
        assert_eq!(ranges, vec![None]);
    }

    #[test]
    fn weapon_props() {
        let text = "Item Class: Warstaves\nRarity: Rare\nBramble Mast\nEzomyte Staff\n--------\nWarstaff\n\
                    Physical Damage: 100-200 (augmented)\nElemental Damage: 10-20 (augmented), 5-15 (augmented)\n\
                    Attacks per Second: 1.30 (augmented)\n--------\nItem Level: 68\n";
        let item = parse(text).unwrap();
        assert_eq!(item.physical_damage, Some(150.0));
        assert_eq!(item.elemental_damage, 25.0);
        assert_eq!(item.attacks_per_second, Some(1.3));
        let item = parse(
            &text.replace("Elemental Damage: 10-20 (augmented), 5-15 (augmented)", "Chaos Damage: 1-59 (augmented)"),
        )
        .unwrap();
        assert_eq!((item.elemental_damage, item.chaos_damage), (0.0, 30.0));
    }

    #[test]
    fn ranges() {
        assert_eq!(strip_roll_ranges("Adds 5(3-6) to 10(9-11) Damage"), "Adds 5 to 10 Damage");
        assert_eq!(strip_roll_ranges("+0.8(0.6-1)% Leech"), "+0.8% Leech");
        assert_eq!(strip_roll_ranges("Grants Level 20 Aspect (Unique)"), "Grants Level 20 Aspect (Unique)");
        assert_eq!(
            strip_roll_ranges("Monsters reflect 18(15-20)% of Physical Damage"),
            "Monsters reflect 18% of Physical Damage"
        );
    }

    #[test]
    fn split_links() {
        assert_eq!(largest_link_group("R-G B-B-B G"), 3);
    }

    #[test]
    fn not_an_item() {
        assert!(parse("hello\nworld").is_none());
        assert!(parse("").is_none());
    }

    #[test]
    fn viscera_without_rarity() {
        let text = "Item Class: Viscera\nLesser Brute's Arm\n--------\nUpper Limb\n--------\nItem Level: 29\n--------\n\
                    { Implicit Modifier }\n+15(10-15) to Strength\n--------\n\
                    Take this to the Wickerman in a town or hideout to attach it.\n";
        let item = parse(text).unwrap();
        assert_eq!(item.class, "Viscera");
        assert_eq!(item.base, "Lesser Brute's Arm");
        let mods: Vec<&str> = item.mods.iter().map(|m| m.text.as_str()).collect();
        assert_eq!(mods, vec!["+15 to Strength"]);
    }

    pub(crate) const FRACTURED_CROWN: &str = "Item Class: Helmets\nRarity: Magic\nFecund Paladin Crown of the Genius\n--------\n\
        Armour: 350\nEnergy Shield: 70\n--------\nItem Level: 84\n--------\n\
        { Fractured Prefix Modifier \"Fecund\" (Tier: 2) — Life }\n+143(130-144) to maximum Life\n\
        { Suffix Modifier \"of the Genius\" (Tier: 2) — Attribute }\n+52(51-55) to Intelligence\n--------\n\
        Fractured Item\n";

    #[test]
    fn wiki_titles() {
        let title = |text: &str| wiki_title(&parse(text).unwrap());
        assert_eq!(title(FRACTURED_CROWN), "Paladin Crown", "a magic item's base");
        assert_eq!(
            title("Item Class: Body Armours\nRarity: Unique\nFoulborn Soul Mantle\nFlamewood Robe\n"),
            "Soul Mantle"
        );
        assert_eq!(
            title("Item Class: Body Armours\nRarity: Unique\nFlamewood Robe\n--------\nUnidentified\n"),
            "Flamewood Robe"
        );
        assert_eq!(title("Item Class: Belts\nRarity: Rare\nWoe Cord\nLeather Belt\n"), "Leather Belt");
        assert_eq!(title("Item Class: Belts\nRarity: Normal\nSuperior Leather Belt\n"), "Leather Belt");
        assert_eq!(title("Item Class: Maps\nRarity: Normal\nBlighted Strand Map\n"), "Strand Map");
        assert_eq!(title("Item Class: Waystones\nRarity: Normal\nWaystone (Tier 14)\n"), "Waystone");
        assert_eq!(title("Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n"), "Divine Orb");
    }

    #[test]
    fn magic_base_and_markers() {
        let item = parse(FRACTURED_CROWN).unwrap();
        assert_eq!(item.base, "Paladin Crown");
        assert_eq!(item.name.as_deref(), Some("Fecund Paladin Crown of the Genius"));
        assert!(item.fractured_item);
        let mods: Vec<_> = item.mods.iter().map(|m| (m.kind, m.text.as_str(), m.tier)).collect();
        assert_eq!(
            mods,
            vec![
                (ModKind::Fractured, "+143 to maximum Life", Some(2)),
                (ModKind::Explicit, "+52 to Intelligence", Some(2)),
            ]
        );
        // Plain Ctrl+C marks the mod after it instead.
        let plain = parse("Item Class: Helmets\nRarity: Magic\nFecund Paladin Crown of the Genius\n--------\n\
            Item Level: 84\n--------\n+143 to maximum Life (fractured)\n+52 to Intelligence\n--------\nFractured Item\n")
        .unwrap();
        assert_eq!(plain.mods[0].kind, ModKind::Fractured);
        let crafted = parse(&FRACTURED_CROWN.replace(
            "{ Suffix Modifier \"of the Genius\" (Tier: 2)",
            "{ Master Crafted Suffix Modifier \"of the Genius\" (Rank: 2)",
        ))
        .unwrap();
        assert_eq!(crafted.mods[1].kind, ModKind::Crafted);
        let shaped = parse(&FRACTURED_CROWN.replace("Fractured Item", "Shaper Item\nElder Item")).unwrap();
        assert_eq!(shaped.influences, vec!["shaper", "elder"]);
    }

    #[test]
    fn catalyst_increase() {
        assert_eq!(
            header_tags("{ Prefix Modifier \"Virile\" (Tier: 3) — Life, Defences }"),
            (vec!["Life".into(), "Defences".into()], None)
        );
        assert_eq!(
            header_tags("{ Unique Modifier — Damage, Elemental  — 20% Increased }"),
            (vec!["Damage".into(), "Elemental".into()], Some(20))
        );
        assert_eq!(header_tags("{ Suffix Modifier \"of Ire\" (Tier: 1) — 10% Increased }"), (vec![], Some(10)));
        assert_eq!(header_tags("{ Unique Modifier }"), (vec![], None));

        let raise = |line: &str, pct| {
            let (text, mut ranges) = split_roll_ranges(line);
            (apply_increase(&text, &mut ranges, pct), ranges)
        };
        // 34 * 1.2 = 40.8: truncated like the game.
        assert_eq!(raise("34(30-40)% increased Damage", 20), ("40% increased Damage".into(), vec![Some((36.0, 48.0))]));
        assert_eq!(
            raise("Adds 5(3-6) to 10(9-11) Damage", 20),
            ("Adds 6 to 12 Damage".into(), vec![Some((3.0, 7.0)), Some((10.0, 13.0))])
        );
        assert_eq!(raise("+0.8(0.6-1)% Leech", 20), ("+0.96% Leech".into(), vec![Some((0.72, 1.2))]));
        assert_eq!(raise("-12(-12--9)% to Resistances", 20), ("-14% to Resistances".into(), vec![Some((10.0, 14.0))]));
        // A number without a range isn't touched.
        assert_eq!(raise("10% chance", 20).0, "10% chance");
    }

    #[test]
    fn catalyst_unscalable() {
        let text = "Item Class: Amulets\nRarity: Rare\nFoo\nOnyx Amulet\n--------\nItem Level: 80\n--------\n\
                    { Prefix Modifier \"Virile\" (Tier: 1) — Life  — 20% Increased }\n+50(45-54) to maximum Life\n\
                    { Unique Modifier  — 20% Increased }\nGrants Level 20 Aspect \u{2014} Unscalable Value\n";
        let item = parse(text).unwrap();
        let mods: Vec<_> = item.mods.iter().map(|m| (m.text.as_str(), m.increased, m.tags.clone())).collect();
        assert_eq!(
            mods,
            [("+60 to maximum Life", Some(20), vec!["Life".to_string()]), ("Grants Level 20 Aspect", None, vec![])]
        );
    }
}

/// An Inscribed Ultimatum ("Challenge: Survive", "Requires Sacrifice: Orb
/// of Fusing x20", "Reward: Doubles sacrificed Currency"), with the trial's
/// modifiers ("Stalking Ruin III") from the section after. Its reward is
/// `Item::reward`.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Ultimatum {
    pub challenge: Option<String>,
    pub area_level: Option<u32>,
    /// What it takes: "Orb of Fusing", a unique, or "Mirrorable, Rare Item".
    pub sacrifice: Option<String>,
    /// How many ("x20"); 1 when it doesn't say.
    pub count: u32,
    pub mods: Vec<String>,
}

fn ultimatum(item: &Item, sections: &[Vec<&str>]) -> Option<Ultimatum> {
    if item.base != "Inscribed Ultimatum" {
        return None;
    }
    let at = sections.iter().position(|s| s.iter().any(|l| l.starts_with("Challenge: ")))?;
    let mut u = Ultimatum { count: 1, ..Default::default() };
    for line in &sections[at] {
        if let Some(v) = line.strip_prefix("Challenge: ") {
            u.challenge = Some(v.to_string());
        } else if let Some(v) = line.strip_prefix("Area Level: ") {
            u.area_level = leading_number(v);
        } else if let Some(v) = line.strip_prefix("Requires Sacrifice: ") {
            let (name, count) = match v.rsplit_once(" x") {
                Some((name, n)) if n.parse::<u32>().is_ok() => (name, n.parse().unwrap()),
                _ => (v, 1),
            };
            u.sacrifice = Some(name.to_string());
            u.count = count;
        }
    }
    u.mods = sections.get(at + 1).map(|s| s.iter().map(|l| l.to_string()).collect()).unwrap_or_default();
    Some(u)
}

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Warrant {
    pub build: String,
    pub level: Option<u32>,
    pub skills: Vec<String>,
}

/// A Mercenary Warrant: "Build:" and "Mercenary Level:" lines, then a
/// section per skill (the skill, then its supports, "Return (Tier: 3)"),
/// then its usage text.
fn warrant(item: &Item, sections: &[Vec<&str>]) -> Option<Warrant> {
    if item.base != "Mercenary Warrant" {
        return None;
    }
    let at = sections.iter().position(|s| s.iter().any(|l| l.starts_with("Build: ")))?;
    let mut warrant = Warrant::default();
    for line in &sections[at] {
        if let Some(v) = line.strip_prefix("Build: ") {
            warrant.build = v.to_string();
        } else if let Some(v) = line.strip_prefix("Mercenary Level: ") {
            warrant.level = leading_number(v);
        }
    }
    // Usage text and notes are sentences; skill names aren't.
    let skills = sections[at + 1..].iter().filter(|s| !s.iter().any(|l| l.ends_with('.')));
    warrant.skills = skills.flatten().map(|l| l.replace("(Tier: ", "(Tier ")).collect();
    Some(warrant)
}
