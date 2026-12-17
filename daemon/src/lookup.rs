//! Matching a parsed item against poe.ninja data.

use crate::item::Item;
use crate::ninja::{ItemLine, PriceDb, Spark, unique_base};
use crate::trade::templatize;

#[derive(Debug)]
pub struct Price {
    pub label: String,
    pub chaos: f64,
    pub divine: f64,
    pub listings: Option<u32>,
    /// How far to trust it, as poe.ninja grades it: None when enough
    /// listings back it (or poe.ninja doesn't say).
    pub confidence: Option<Confidence>,
    /// The unique this price is for, on an unidentified unique's list of
    /// candidates: the panel checks the item as that one when it's clicked.
    pub unique: Option<String>,
    /// How the price went over the last week, when poe.ninja says.
    pub spark: Option<Spark>,
    /// Where its whole history is, for the panel to ask for (history.rs).
    pub history: Option<String>,
}

/// poe.ninja's warning on a price from few listings: it counts those its
/// price is made from (`count`), warns under 10 ("medium confidence") and
/// hides lines under 5 by default ("low confidence").
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Confidence {
    Low,
    Medium,
}

impl Confidence {
    /// From the listings a price is made from.
    pub fn of(count: u32) -> Option<Confidence> {
        match count {
            0..5 => Some(Confidence::Low),
            5..10 => Some(Confidence::Medium),
            _ => None,
        }
    }

    /// As the panel's price line says it.
    pub fn as_str(self) -> &'static str {
        match self {
            Confidence::Low => "low",
            Confidence::Medium => "medium",
        }
    }
}

pub enum Outcome {
    Found { title: String, prices: Vec<Price> },
    NotFound(String),
    Unsupported(String),
}

/// Heist's experimented base types (poedb's list of 40). Whatever their
/// mods, they sell as their base: priced by poe.ninja's base price.
pub const EXPERIMENTED_BASES: &[&str] = &[
    "Astrolabe Amulet",
    "Simplex Amulet",
    "Cogwork Ring",
    "Geodesic Ring",
    "Micro-Distillery Belt",
    "Accumulator Wand",
    "Congregator Wand",
    "Alternating Sceptre",
    "Oscillating Sceptre",
    "Stabilising Sceptre",
    "Boom Mace",
    "Crack Mace",
    "Crushing Force Magnifier",
    "Impact Force Propagator",
    "Disapprobation Axe",
    "Psychotic Axe",
    "Apex Cleaver",
    "Honed Cleaver",
    "Anarchic Spiritblade",
    "Capricious Spiritblade",
    "Banishing Blade",
    "Blasting Blade",
    "Flashfire Blade",
    "Infernal Blade",
    "Pneumatic Dagger",
    "Pressurised Dagger",
    "Malign Fangs",
    "Void Fangs",
    "Battery Staff",
    "Eventuality Rod",
    "Potentiality Rod",
    "Reciprocation Staff",
    "Foundry Bow",
    "Solarine Bow",
    "Cold-attuned Buckler",
    "Heat-attuned Tower Shield",
    "Magmatic Tower Shield",
    "Polar Buckler",
    "Subsuming Spirit Shield",
    "Transfer-attuned Spirit Shield",
];

/// An experimented base's poe.ninja price, by its item level and influences
/// when known; without an item level, its line at item level 82 without
/// influences (what a buyer would assume, and the cheapest).
pub fn experimented_price(db: &PriceDb, item: &Item) -> Option<Price> {
    if !EXPERIMENTED_BASES.contains(&item.base.as_str()) {
        return None;
    }
    if item.item_level.is_some() {
        let plain = Item { rarity: "Normal".into(), corrupted: false, ..clone_base(item) };
        if let Some(p) = base_prices(db, &plain).into_iter().next() {
            return Some(p);
        }
    }
    let lines = db.bases.get(&item.base)?;
    let line = lines.iter().filter(|l| l.variant.is_none()).min_by_key(|l| l.level_required.unwrap_or(99))?;
    let mut price = line_price(db, line);
    price.label = format!("ilvl {}", line.level_required.unwrap_or(82));
    Some(price)
}

/// The fields base prices go by.
fn clone_base(item: &Item) -> Item {
    Item {
        class: item.class.clone(),
        base: item.base.clone(),
        item_level: item.item_level,
        influences: item.influences.clone(),
        ..Default::default()
    }
}

/// Most variants worth showing for one item (e.g. a unique's rolls).
const MAX_PRICES: usize = 4;

/// A gem sold on the currency exchange: PoE2's lineage support gems
/// ("Arjun's Medal"). They have no level or quality, so each is worth its
/// exchange price, like currency. Not a corrupted one, which the exchange
/// doesn't take.
pub fn is_exchange_gem(db: &PriceDb, item: &Item) -> bool {
    item.rarity == "Gem" && !item.corrupted && db.exchange.contains_key(&item.base)
}

pub fn lookup(db: &PriceDb, item: &Item) -> Outcome {
    let title = item.name.clone().unwrap_or_else(|| item.base.clone());

    // Imbued gems: by gem and built-in support, whatever the level and
    // quality. Never a plain gem's price.
    if item.rarity == "Gem" && (item.imbued || item.imbued_support.is_some()) {
        return imbued_price(db, item);
    }
    // PoE2's lineage support gems have no levels: they're priced below, by
    // the currency exchange.
    if item.rarity == "Gem" && !db.exchange.contains_key(&item.base) {
        return match db.items.get(&item.base).and_then(|lines| best_gem(lines, item)) {
            Some(line) => found(title, vec![line_price(db, line)]),
            None => Outcome::NotFound(format!("No poe.ninja price for {}", item.base)),
        };
    }

    if let Some(outcome) = forbidden_price(db, item) {
        return outcome;
    }
    if item.rarity == "Unique" {
        let lines = match &item.name {
            Some(name) => db.items.get(name),
            None => db.uniques_by_base.get(unique_base(&item.base)), // unidentified
        };
        return match lines.map(|l| unique_prices(db, l, item, item.name.is_none())) {
            Some(prices) if !prices.is_empty() => found(title, prices),
            _ => Outcome::NotFound(format!("No poe.ninja price for {title}")),
        };
    }

    // A Facetor's Lens: poe.ninja has no price by stored experience.
    if item.stored_experience.is_some() {
        return Outcome::Unsupported("Priced by stored experience on the trade site".into());
    }
    // Barya and PoE2's Inscribed Ultimatums: poe.ninja has no price by area
    // level.
    if crate::trade::is_trial_key(item) {
        return Outcome::Unsupported("Priced by area level on the trade site".into());
    }

    if is_valdo_map(item) {
        let Some(reward) = &item.reward else {
            return Outcome::NotFound("No reward read on this Valdo map".into());
        };
        let mut prices = db.valdo.get(reward).map(|lines| valdo_prices(db, lines, item)).unwrap_or_default();
        prices.extend(named_unique_prices(db, reward.strip_prefix("Foil ").unwrap_or(reward), ""));
        return if prices.is_empty() {
            Outcome::NotFound(format!("No poe.ninja price for a Valdo map with {reward}"))
        } else {
            found(title, prices)
        };
    }

    if let Some(u) = &item.ultimatum {
        let prices = ultimatum_prices(db, item, u);
        return if prices.is_empty() {
            Outcome::NotFound("No poe.ninja price for this Inscribed Ultimatum's trade".into())
        } else {
            found(title, prices)
        };
    }

    if crate::trade::is_temple(item) {
        let prices = temple_prices(db, item);
        return if prices.is_empty() {
            Outcome::NotFound("No poe.ninja price for this temple".into())
        } else {
            found(title, prices)
        };
    }

    // Scrying Orbs: a line per map area.
    if let Some(area) = item.map_area.as_ref().filter(|_| item.base == "Scrying Orb") {
        let title = format!("{} ({area})", item.base);
        return match db.scrying.get(area) {
            Some(line) => found(title, vec![line_price(db, line)]),
            None => Outcome::NotFound(format!("No poe.ninja price for {title}")),
        };
    }

    // Wombgifts: a line per item level bracket.
    if item.class == "Wombgifts" {
        return match db.items.get(&item.base).map(|lines| wombgift_prices(db, lines, item)) {
            Some(prices) if !prices.is_empty() => found(title, prices),
            _ => Outcome::NotFound(format!("No poe.ninja price for {title}")),
        };
    }

    // Currency, fragments, essences, divination cards, omens, ...
    if let Some(&chaos) = db.exchange.get(&item.base) {
        let spark = db.exchange_spark.get(&item.base).cloned();
        let history = db.exchange_history.get(&item.base).cloned();
        let mut prices = vec![Price {
            label: "each".to_string(),
            chaos,
            divine: db.to_divine(chaos),
            listings: None,
            confidence: None,
            unique: None,
            spark: spark.clone(),
            history: history.clone(),
        }];
        if let Some(stack) = item.stack_size.filter(|&n| n > 1) {
            let total = chaos * stack as f64;
            prices.push(Price {
                label: format!("stack of {stack}"),
                chaos: total,
                divine: db.to_divine(total),
                listings: None,
                confidence: None,
                unique: None,
                spark,
                history,
            });
        }
        return found(title, prices);
    }

    // Wickerman limbs: one line per limb and implicit, the implicits'
    // templates as the variant ("+# to Strength", joined by " / ").
    if item.class == "Viscera" {
        return match db.items.get(&item.base) {
            Some(lines) => found(title, viscera_prices(db, lines, item)),
            None => Outcome::NotFound(format!("No poe.ninja price for {title}")),
        };
    }

    // A conqueror's or Elder guardian's map: its own line, not its base's,
    // and the fragment its boss drops.
    let boss = boss_map_prices(db, item);
    if !boss.is_empty() {
        return found(title, boss);
    }

    // Maps, invitations, beasts: listed by name.
    let named = item.name.as_ref().and_then(|n| db.items.get(n));
    if let Some(lines) = named.or_else(|| db.items.get(&item.base)) {
        let mut prices: Vec<Price> = lines.iter().map(|l| line_price(db, l)).collect();
        prices.truncate(MAX_PRICES);
        return found(title, prices);
    }

    // A white Precursor Tablet has no mods to search by.
    if item.rarity == "Normal"
        && let Some(price) = tablet_price(db, item)
    {
        return found(title, vec![price]);
    }

    if matches!(item.rarity.as_str(), "Rare" | "Magic" | "Normal") {
        return Outcome::Unsupported("No trade search for this kind of item".into());
    }
    Outcome::NotFound(format!("No poe.ninja price for {title}"))
}

/// poe.ninja's price for what an unfinished item is worth as a base, shown
/// next to its trade filters: plain bases of item level 82+ (by item level
/// and influences) and white or magic cluster jewels (by enchant, passive
/// count and item level bracket). Empty for anything else.
pub fn base_prices(db: &PriceDb, item: &Item) -> Vec<Price> {
    // A magic or rare map is worth at least its conqueror, guardian or base
    // (and its boss's fragment).
    if crate::mapcheck::is_map_like(item) {
        return boss_map_prices(db, item);
    }
    if item.base.contains("Cluster Jewel") && matches!(item.rarity.as_str(), "Normal" | "Magic") {
        return cluster_price(db, item).into_iter().collect();
    }
    if let Some(price) = tablet_price(db, item) {
        return vec![price];
    }
    let plain = item.rarity == "Normal" && !item.corrupted && !item.fractured_item && !item.synthesised;
    let Some(ilvl) = item.item_level.filter(|&l| plain && l >= 82) else { return Vec::new() };
    let Some(lines) = db.bases.get(&item.base) else { return Vec::new() };
    // "Shaper/Elder" or "Warlord/Hunter": poe.ninja's order varies.
    let mut want: Vec<String> = item.influences.iter().map(|i| i.to_string()).collect();
    want.sort();
    let line = lines.iter().find(|l| {
        let mut have: Vec<String> =
            l.variant.iter().flat_map(|v| v.split('/')).map(|s| s.trim().to_lowercase()).collect();
        have.sort();
        l.level_required == Some(ilvl.min(86)) && have == want
    });
    line.map(|l| {
        let mut price = line_price(db, l);
        let level = if ilvl >= 86 { "86+".to_string() } else { ilvl.to_string() };
        price.label = match &l.variant {
            Some(v) => format!("ilvl {level} {}", v.replace('/', " + ")),
            None => format!("ilvl {level}"),
        };
        price
    })
    .into_iter()
    .collect()
}

/// A Forbidden Flame's or Flesh's price, by the passive it allocates
/// ("Allocates Essence Glutton if you have the matching modifier on
/// Forbidden Flesh"). None for anything else, or one without that line
/// (unidentified), which is priced as any other unique.
fn forbidden_price(db: &PriceDb, item: &Item) -> Option<Outcome> {
    let name = item.name.as_deref().filter(|n| *n == "Forbidden Flame" || *n == "Forbidden Flesh")?;
    if item.rarity != "Unique" {
        return None;
    }
    let passive = item.mods.iter().find_map(|m| {
        let rest = m.text.strip_prefix("Allocates ")?;
        rest.split_once(" if you have the matching modifier on Forbidden ").map(|(passive, _)| passive)
    })?;
    let title = name.to_string();
    Some(match db.forbidden.get(&(name.to_string(), passive.to_string())) {
        Some(line) => {
            let mut price = line_price(db, line);
            price.label = passive.to_string();
            found(title, vec![price])
        }
        None => Outcome::NotFound(format!("No poe.ninja price for a {name} with {passive}")),
    })
}

/// An imbued gem's price by its gem and built-in support ("Supported by
/// Level 1 Lifetap"), labelled with the support.
fn imbued_price(db: &PriceDb, item: &Item) -> Outcome {
    let title = item.name.clone().unwrap_or_else(|| item.base.clone());
    let Some(support) = item.imbued_support.as_deref().and_then(|s| {
        let rest = s.strip_prefix("Supported by Level ")?;
        rest.split_once(' ').map(|(_, name)| name)
    }) else {
        return Outcome::NotFound("No built-in support read on this imbued gem".into());
    };
    match db.imbued.get(&(item.base.clone(), support.to_string())) {
        Some(line) => {
            let mut price = line_price(db, line);
            price.label = format!("imbued {support}");
            found(title, vec![price])
        }
        None => Outcome::NotFound(format!("No poe.ninja price for {} imbued with {support}", item.base)),
    }
}

/// A PoE2 Precursor Tablet's price by its base and rarity: poe.ninja's
/// line for any tablet of those, whatever its mods. A magic tablet's base
/// is found in its name ("Elevated Ritual Tablet of the Exile").
fn tablet_price(db: &PriceDb, item: &Item) -> Option<Price> {
    let lines = db.tablets.get(&item.base).or_else(|| {
        let name = format!(" {} ", item.base);
        let bases = db.tablets.iter().filter(|(base, _)| name.contains(&format!(" {base} ")));
        bases.max_by_key(|(base, _)| base.len()).map(|(_, lines)| lines)
    })?;
    let line = lines.iter().find(|l| l.variant.as_deref() == Some(item.rarity.as_str()))?;
    let mut price = line_price(db, line);
    price.label = format!("any {}", item.rarity.to_lowercase());
    Some(price)
}

/// A map base poe.ninja prices on its own, whatever its tier and mods.
const SHAPER_GUARDIAN_MAP: &str = "Shaper Guardian Map";

/// The fragments a Shaper Guardian Map can drop: the player picks its
/// guardian at the map device, so it's worth any of them.
const SHAPER_FRAGMENTS: [&str; 4] =
    ["Fragment of the Phoenix", "Fragment of the Minotaur", "Fragment of the Hydra", "Fragment of the Chimera"];

/// Who a map's implicit says is in it: a conqueror in their citadel ("Map
/// contains Drox's Citadel") or an Elder guardian ("Map is occupied by The
/// Enslaver").
pub struct MapBoss<'a> {
    /// "Drox", "The Enslaver".
    pub who: &'a str,
    pub citadel: bool,
}

impl MapBoss<'_> {
    /// The implicit as the trade site words it, without what the game's
    /// copy may add after it ("(...)").
    pub fn implicit(&self) -> String {
        if self.citadel {
            format!("Map contains {}'s Citadel", self.who)
        } else {
            format!("Map is occupied by {}", self.who)
        }
    }

    /// The fragment the boss drops, by poe.ninja's name: a conqueror's
    /// Crest, an Elder guardian's Fragment for the Elder or a Shaper
    /// guardian's for the Shaper.
    pub fn fragment(&self) -> Option<String> {
        if self.citadel {
            return Some(format!("{}'s Crest", self.who));
        }
        let name = match self.who {
            "The Enslaver" => "Fragment of Enslavement",
            "The Eradicator" => "Fragment of Eradication",
            "The Constrictor" => "Fragment of Constriction",
            "The Purifier" => "Fragment of Purification",
            "The Phoenix" => "Fragment of the Phoenix",
            "The Minotaur" => "Fragment of the Minotaur",
            "The Hydra" => "Fragment of the Hydra",
            "The Chimera" => "Fragment of the Chimera",
            _ => return None,
        };
        Some(name.to_string())
    }
}

/// The boss a map's implicit names, if any (see `MapBoss`).
pub fn map_boss(item: &Item) -> Option<MapBoss<'_>> {
    if !crate::mapcheck::is_map_like(item) {
        return None;
    }
    item.mods.iter().find_map(|m| {
        let text = m.text.as_str();
        let (who, citadel) = match text.strip_prefix("Map contains ") {
            Some(rest) => (rest.split_once("'s Citadel")?.0, true),
            None => (text.strip_prefix("Map is occupied by ")?, false),
        };
        // The user's copy may elide a reminder: "The Enslaver(...)".
        let who = who.split_once('(').map_or(who, |(w, _)| w).trim();
        (!who.is_empty()).then_some(MapBoss { who, citadel })
    })
}

/// A conqueror's or Elder guardian's map's prices: poe.ninja's line for the
/// map, listed by who and base ("Drox Map (Tier 16)", "The Enslaver Vaal
/// Temple Map") at several times a plain map's price, and the fragment its
/// boss drops. A Shaper Guardian Map's: its base's line and each guardian's
/// fragment. Empty for any other map.
fn boss_map_prices(db: &PriceDb, item: &Item) -> Vec<Price> {
    if item.base == SHAPER_GUARDIAN_MAP && crate::mapcheck::is_map_like(item) {
        let line = db.items.get(&item.base).and_then(|l| l.first());
        let map = line.map(|l| Price { label: l.name.clone(), ..line_price(db, l) });
        let fragments = SHAPER_FRAGMENTS.iter().filter_map(|name| exchange_price(db, name));
        return map.into_iter().chain(fragments).collect();
    }
    let Some(boss) = map_boss(item) else { return Vec::new() };
    let line = db.items.get(&format!("{} {}", boss.who, item.base)).and_then(|l| l.first());
    let map = line.map(|l| Price { label: l.name.clone(), ..line_price(db, l) });
    let fragment = boss.fragment().and_then(|name| exchange_price(db, &name));
    map.into_iter().chain(fragment).collect()
}

/// An exchange item's price, labelled with its name.
fn exchange_price(db: &PriceDb, name: &str) -> Option<Price> {
    let chaos = *db.exchange.get(name)?;
    Some(Price {
        label: name.to_string(),
        chaos,
        divine: db.to_divine(chaos),
        listings: None,
        confidence: None,
        unique: None,
        spark: db.exchange_spark.get(name).cloned(),
        history: db.exchange_history.get(name).cloned(),
    })
}

/// A Valdo map: a rare map that's worth its reward ("Foil Mageblood"), not
/// its mods. poe.ninja has it by reward, not as a rare.
pub fn is_valdo_map(item: &Item) -> bool {
    item.base == "Valdo Map"
}

/// poe.ninja lists each Valdo map for sale on its own line, its price set by
/// how hard its mods are as much as by its reward. The map itself when it's
/// listed, then the median, lowest and highest of the maps with its reward.
fn valdo_prices(db: &PriceDb, lines: &[ItemLine], item: &Item) -> Vec<Price> {
    let mut sorted: Vec<&ItemLine> = lines.iter().collect();
    sorted.sort_by(|a, b| a.chaos_value.total_cmp(&b.chaos_value));
    let priced = |line: &ItemLine, label: String| Price { label, ..line_price(db, line) };
    // A median, lowest or highest is a different map from one week to the
    // next: one map's week would pass for the reward's.
    let summary = |line: &ItemLine, label: String| Price { spark: None, history: None, ..priced(line, label) };
    let mut prices = Vec::new();
    if let Some(own) = sorted.iter().find(|l| item.name.as_ref() == Some(&l.name)) {
        prices.push(priced(own, "this map".into()));
    }
    let n = sorted.len();
    match n {
        0 => {}
        1 => prices.push(priced(sorted[0], "the only one listed".into())),
        _ => {
            if n >= 3 {
                prices.push(summary(sorted[(n - 1) / 2], format!("median of {n}")));
            }
            prices.push(summary(sorted[0], "lowest".into()));
            prices.push(summary(sorted[n - 1], "highest".into()));
        }
    }
    prices
}

/// A unique a Valdo map or Inscribed Ultimatum gives or takes, as
/// poe.ninja prices it: by variant ("Mageblood (4 Flasks)"), labelled with
/// `prefix` ("Reward: "). poe.ninja has no foil uniques: a Valdo map's
/// "Foil Mageblood" is priced as the plain one. Its unlinked lines, the most
/// listed first.
fn named_unique_prices(db: &PriceDb, name: &str, prefix: &str) -> Vec<Price> {
    let mut lines: Vec<&ItemLine> =
        db.items.get(name).into_iter().flatten().filter(|l| l.links.is_none_or(|n| n < 5)).collect();
    lines.sort_by_key(|l| std::cmp::Reverse(l.listing_count.unwrap_or(0)));
    lines
        .into_iter()
        .take(MAX_PRICES)
        .map(|l| {
            let price = line_price(db, l);
            let label = if price.label.is_empty() {
                format!("{prefix}{name}")
            } else {
                format!("{prefix}{name} ({})", price.label)
            };
            Price { label, ..price }
        })
        .collect()
}

/// An Inscribed Ultimatum is worth what winning its trial gains: a doubled
/// sacrifice of currency or cards gains as much again ("Wins Orb of Fusing
/// x20"); a unique reward is the reward's price, next to the sacrifice's.
/// poe.ninja can't price a mirrored copy.
fn ultimatum_prices(db: &PriceDb, item: &Item, u: &crate::item::Ultimatum) -> Vec<Price> {
    let (Some(reward), Some(sacrifice)) = (item.reward.as_deref(), u.sacrifice.as_deref()) else { return Vec::new() };
    match reward {
        "Item and Mirrored Copy" => Vec::new(),
        "Doubles sacrificed Currency" | "Doubles sacrificed Divination Cards" => {
            let Some(&each) = db.exchange.get(sacrifice) else { return Vec::new() };
            let chaos = each * u.count as f64;
            let label =
                if u.count > 1 { format!("Wins {sacrifice} x{}", u.count) } else { format!("Wins {sacrifice}") };
            vec![Price {
                label,
                chaos,
                divine: db.to_divine(chaos),
                listings: None,
                confidence: None,
                unique: None,
                spark: db.exchange_spark.get(sacrifice).cloned(),
                history: db.exchange_history.get(sacrifice).cloned(),
            }]
        }
        _ => {
            let mut prices = named_unique_prices(db, reward, "Reward: ");
            prices.extend(named_unique_prices(db, sacrifice, "Sacrifice: "));
            prices
        }
    }
}

/// A Chronicle of Atzoatl: poe.ninja prices a temple by each room it has
/// open (the Apex of Atzoatl among them, when it isn't obstructed), so it's
/// worth about what its best room is. Its most valuable open rooms, best
/// first.
fn temple_prices(db: &PriceDb, item: &Item) -> Vec<Price> {
    let rooms = temple_rooms(db, item);
    rooms.iter().take(MAX_PRICES).map(|l| Price { label: l.name.clone(), ..line_price(db, l) }).collect()
}

/// A Chronicle's open rooms poe.ninja has, the most valuable first.
fn temple_rooms<'a>(db: &'a PriceDb, item: &Item) -> Vec<&'a ItemLine> {
    let mut rooms: Vec<&ItemLine> = item.open_rooms.iter().filter_map(|r| db.temple_rooms.get(r)).collect();
    rooms.sort_by(|a, b| b.chaos_value.total_cmp(&a.chaos_value));
    rooms
}

/// A Chronicle's most valuable open room by poe.ninja, as its text has it.
pub fn best_temple_room<'a>(db: &'a PriceDb, item: &Item) -> Option<&'a str> {
    temple_rooms(db, item).first().map(|l| l.name.as_str())
}

/// A Wombgift's line for its item level: the highest bracket at or below it.
/// Without an item level, every bracket's.
fn wombgift_prices(db: &PriceDb, lines: &[ItemLine], item: &Item) -> Vec<Price> {
    let mut sorted: Vec<&ItemLine> = lines.iter().collect();
    sorted.sort_by_key(|l| l.level_required.unwrap_or(1));
    let label = |l: &ItemLine| Price { label: format!("ilvl {}+", l.level_required.unwrap_or(1)), ..line_price(db, l) };
    match item.item_level {
        Some(ilvl) => {
            sorted.iter().rev().find(|l| l.level_required.unwrap_or(1) <= ilvl).map(|l| label(l)).into_iter().collect()
        }
        None => sorted.into_iter().map(label).collect(),
    }
}

/// "Adds 8 Passive Skills" and "Added Small Passive Skills grant: ..."
/// (one line per grant; poe.ninja joins them with ", ").
fn cluster_price(db: &PriceDb, item: &Item) -> Option<Price> {
    let passives = item.mods.iter().find_map(|m| {
        m.text
            .strip_prefix("Adds ")?
            .strip_suffix(" Passive Skills")
            .or_else(|| m.text.strip_prefix("Adds ")?.strip_suffix(" Passive Skill"))?
            .parse::<u32>()
            .ok()
    })?;
    let grants: Vec<&str> =
        item.mods.iter().filter_map(|m| m.text.strip_prefix("Added Small Passive Skills grant: ")).collect();
    if grants.is_empty() {
        return None;
    }
    let enchant = grants.join(", ");
    let bracket = cluster_bracket(item.item_level.unwrap_or(1));
    let variant = format!("{passives} passive{}", if passives == 1 { "" } else { "s" });
    let lines = db.clusters.get(&item.base)?;
    let line = lines
        .iter()
        .filter(|l| l.name == enchant && l.variant.as_deref() == Some(variant.as_str()))
        // Its own bracket, or the best one below it.
        .filter(|l| l.level_required.unwrap_or(1) <= bracket)
        .max_by_key(|l| l.level_required.unwrap_or(1))?;
    let mut price = line_price(db, line);
    price.label = format!("ilvl {}+", line.level_required.unwrap_or(1));
    Some(price)
}

/// The item level brackets clusters are sold by (they decide which notables
/// can roll): 1, 50, 68, 75 and 84.
fn cluster_bracket(ilvl: u32) -> u32 {
    [84, 75, 68, 50].into_iter().find(|&b| ilvl >= b).unwrap_or(1)
}

/// An unidentified unique once its art says which unique it is: only the
/// lines of `names` (several when uniques share their art, like a
/// Foulborn one and its original), named only if there are several.
pub fn unique_prices_named(db: &PriceDb, item: &Item, names: &[String]) -> Outcome {
    let lines: Vec<ItemLine> = db
        .uniques_by_base
        .get(unique_base(&item.base))
        .map(|lines| lines.iter().filter(|l| names.contains(&l.name)).cloned().collect())
        .unwrap_or_default();
    let prices = unique_prices(db, &lines, item, names.len() > 1);
    if prices.is_empty() {
        return Outcome::NotFound(format!("No poe.ninja price for {}", names.join(" / ")));
    }
    found(names.join(" / "), prices)
}

/// An unidentified unique's candidates by art: (art URL, names of the
/// uniques with that art), in poe.ninja's order. Empty unless there's more
/// than one art to tell apart.
pub fn unique_arts(db: &PriceDb, item: &Item) -> Vec<(String, Vec<String>)> {
    if item.rarity != "Unique" || item.name.is_some() {
        return Vec::new();
    }
    let mut arts: Vec<(String, Vec<String>)> = Vec::new();
    for line in db.uniques_by_base.get(unique_base(&item.base)).into_iter().flatten() {
        let Some(icon) = &line.icon else { return Vec::new() }; // can't rule that one out
        match arts.iter_mut().find(|(url, _)| url == icon) {
            Some((_, names)) if names.contains(&line.name) => {}
            Some((_, names)) => names.push(line.name.clone()),
            None => arts.push((icon.clone(), vec![line.name.clone()])),
        }
    }
    if arts.len() < 2 { Vec::new() } else { arts }
}

/// Every art an art match could need: those of the uniques on bases where
/// uniques look different (see unique_arts), for fetching ahead of time.
pub fn matchable_arts(db: &PriceDb) -> Vec<String> {
    let mut out = Vec::new();
    for lines in db.uniques_by_base.values() {
        let mut arts: Vec<&String> = lines.iter().filter_map(|l| l.icon.as_ref()).collect();
        arts.sort();
        arts.dedup();
        if arts.len() >= 2 {
            out.extend(arts.into_iter().cloned());
        }
    }
    out.sort();
    out.dedup();
    out
}

fn found(title: String, prices: Vec<Price>) -> Outcome {
    Outcome::Found { title, prices }
}

fn line_price(db: &PriceDb, line: &ItemLine) -> Price {
    let mut label = line.variant.clone().unwrap_or_default();
    if let Some(links) = line.links.filter(|&l| l >= 5) {
        label = if label.is_empty() { format!("{links}L") } else { format!("{label}, {links}L") };
    }
    Price {
        label,
        chaos: line.chaos_value,
        divine: line.divine_value.unwrap_or_else(|| db.to_divine(line.chaos_value)),
        listings: line.listing_count,
        // What poe.ninja grades by; PoE2's lines only have the listings.
        confidence: line.count.or(line.listing_count).and_then(Confidence::of),
        unique: None,
        spark: line.spark_line.clone(),
        history: line.history_ref(),
    }
}

/// poe.ninja lists 5L/6L uniques separately; anything below 5 links is the
/// unlinked line. Of a unique's variants, those the item's mods match (see
/// matching_variants), or all of them when its mods can't tell.
/// `named`: label each price with its unique's name (an unidentified item,
/// which could be any of them).
fn unique_prices(db: &PriceDb, lines: &[ItemLine], item: &Item, named: bool) -> Vec<Price> {
    // PoE2 lists a unique on each of its bases ("Runemastered Wrapped
    // Greathelm" and "Wrapped Greathelm"): the item's own, when listed. A
    // unique map's tier doesn't count (see unique_base).
    let same_base: Vec<&ItemLine> =
        lines.iter().filter(|l| l.base_type.as_deref().map(unique_base) == Some(unique_base(&item.base))).collect();
    let lines: Vec<&ItemLine> = if same_base.is_empty() { lines.iter().collect() } else { same_base };
    let want = if item.links >= 5 { Some(item.links) } else { None };
    let mut matching: Vec<&ItemLine> = lines.iter().copied().filter(|l| l.links.filter(|&n| n >= 5) == want).collect();
    if matching.is_empty() {
        matching = lines;
    }
    let mut matching = matching_variants(matching, item);
    // Most-listed first: those prices are the most trustworthy.
    matching.sort_by_key(|l| std::cmp::Reverse(l.listing_count.unwrap_or(0)));
    matching
        .into_iter()
        .take(MAX_PRICES)
        .map(|l| {
            let mut price = line_price(db, l);
            // Unidentified: several uniques share the base, so say which.
            if named {
                price.unique = Some(l.name.clone());
                price.label =
                    if price.label.is_empty() { l.name.clone() } else { format!("{} ({})", l.name, price.label) };
            }
            price
        })
        .collect()
}

/// A unique's variants (Ralakesh's Impatience's "Power" and "Frenzy",
/// Foulborn uniques' mutations) differ in some of their mods. Each line
/// scores the mods that set it apart from the others: +1 for each the item
/// has, -1 for each it lacks (so a mod poe.ninja words differently from the
/// game costs a point, not the match). The best-scoring lines are kept; all
/// of them when there's nothing to compare (an unidentified item, lines
/// without mods).
fn matching_variants<'a>(lines: Vec<&'a ItemLine>, item: &Item) -> Vec<&'a ItemLine> {
    // An unidentified item's "mods" are lines like "Monster Level: 83".
    if lines.len() < 2 || item.unidentified || item.mods.is_empty() {
        return lines;
    }
    let have: Vec<(String, Vec<f64>)> = item
        .mods
        .iter()
        .map(|m| {
            let (template, values) = templatize(&m.text);
            (unsigned(&template), values)
        })
        .collect();
    let patterns: Vec<Vec<ModPattern>> = lines.iter().map(|l| l.mod_lines().map(mod_pattern).collect()).collect();
    let mut any_apart = false;
    let scores: Vec<i32> = patterns
        .iter()
        .enumerate()
        .map(|(i, own)| {
            let others: Vec<&Vec<ModPattern>> =
                patterns.iter().enumerate().filter(|&(j, _)| j != i).map(|(_, o)| o).collect();
            own.iter()
                .filter_map(|p| {
                    let found = match p.apart(&others)? {
                        // Only this line has the mod: any roll of it counts
                        // (a line from few listings gives its rolls, not ranges).
                        Apart::ByText => have.iter().any(|(t, _)| *t == p.template),
                        // "Leftmost 3 Magic Utility Flasks" vs 4: the number counts.
                        Apart::ByNumbers => have.iter().any(|(t, v)| p.matches(t, v)),
                    };
                    any_apart = true;
                    Some(if found { 1 } else { -1 })
                })
                .sum()
        })
        .collect();
    if !any_apart {
        return lines;
    }
    let best = scores.iter().copied().max().unwrap_or(0);
    lines.into_iter().zip(scores).filter(|&(_, s)| s == best).map(|(l, _)| l).collect()
}

/// The item's mods that are one of its unique's alternatives: The Light of
/// Meaning has one of 13 fixed mods, which poe.ninja lists together on one
/// line. When the line has mods the item lacks, the item's mods it does
/// have are what tell its copies apart, fixed or not. A wrong guess costs
/// nothing: every copy has the mods every copy has.
pub fn alternative_mods(db: &PriceDb, item: &Item) -> Vec<String> {
    let Some(lines) = item.name.as_ref().and_then(|n| db.items.get(n)) else { return Vec::new() };
    if item.rarity != "Unique" || item.unidentified {
        return Vec::new();
    }
    let matching = matching_variants(lines.iter().collect(), item);
    let Some(line) = matching.into_iter().max_by_key(|l| l.listing_count.unwrap_or(0)) else { return Vec::new() };
    let patterns: Vec<ModPattern> = line.mod_lines().map(mod_pattern).collect();
    let have: Vec<(&str, String, Vec<f64>)> = item
        .mods
        .iter()
        .map(|m| {
            let (template, values) = templatize(&m.text);
            (m.text.as_str(), unsigned(&template), values)
        })
        .collect();
    let lacks = patterns.iter().any(|p| !have.iter().any(|(_, t, v)| p.matches(t, v)));
    if !lacks {
        return Vec::new();
    }
    have.into_iter().filter(|(_, t, v)| patterns.iter().any(|p| p.matches(t, v))).map(|(m, ..)| m.to_string()).collect()
}

/// How a mod sets its line apart from the others.
enum Apart {
    /// No other line has this mod.
    ByText,
    /// Others have it, but not every one with these numbers.
    ByNumbers,
}

/// A mod as poe.ninja words it: its template, as unsigned() makes it ("#%
/// to cold resistance"), and for each number the number itself, or None
/// for a roll range ("(15-25)"), which any roll matches.
#[derive(Debug)]
struct ModPattern {
    template: String,
    values: Vec<Option<f64>>,
}

impl ModPattern {
    fn matches(&self, template: &str, values: &[f64]) -> bool {
        self.template == template
            && self.values.len() == values.len()
            && self.values.iter().zip(values).all(|(want, have)| want.is_none_or(|w| (w - have).abs() < 1e-6))
    }

    /// Whether some roll of `self` could also be `other`'s.
    fn overlaps(&self, other: &ModPattern) -> bool {
        self.template == other.template
            && self.values.len() == other.values.len()
            && self.values.iter().zip(&other.values).all(|(a, b)| match (a, b) {
                (Some(a), Some(b)) => (a - b).abs() < 1e-6,
                _ => true,
            })
    }

    /// None when every other line has this mod too.
    fn apart(&self, others: &[&Vec<ModPattern>]) -> Option<Apart> {
        if others.iter().all(|o| o.iter().any(|p| p.overlaps(self))) {
            None
        } else if others.iter().all(|o| o.iter().all(|p| p.template != self.template)) {
            Some(Apart::ByText)
        } else {
            Some(Apart::ByNumbers)
        }
    }
}

fn mod_pattern(text: &str) -> ModPattern {
    let mut template = String::new();
    let mut values = Vec::new();
    let mut rest = text;
    while let Some(c) = rest.chars().next() {
        if let Some(after) = rest.strip_prefix('(').and_then(roll_range) {
            template.push('#');
            values.push(None);
            rest = after;
        } else if c.is_ascii_digit() {
            let end = rest.find(|d: char| !d.is_ascii_digit() && d != '.').unwrap_or(rest.len());
            let (num, tail) = rest.split_at(end);
            let (template_part, nums) = templatize(num);
            template.push_str(&template_part);
            values.extend(nums.into_iter().map(Some));
            rest = tail;
        } else {
            template.push(c);
            rest = &rest[c.len_utf8()..];
        }
    }
    ModPattern { template: unsigned(&template), values }
}

/// A template lowercased and without the signs of its numbers: "+(-13-13)%"
/// rolls "+5%" or "-5%", and "-(50-40)" reads "-44".
fn unsigned(template: &str) -> String {
    let mut out = String::new();
    for c in template.chars() {
        if c == '#' {
            while out.ends_with(['+', '-']) {
                out.pop();
            }
        }
        out.extend(c.to_lowercase());
    }
    out
}

/// "15-25)..." (after the "(") -> what follows the ")". Either end may be
/// negative ("-25--15)").
fn roll_range(s: &str) -> Option<&str> {
    let (inner, after) = s.split_once(')')?;
    let is_num = |n: &str| n.parse::<f64>().is_ok();
    let ok = inner.char_indices().skip(1).any(|(i, c)| c == '-' && is_num(&inner[..i]) && is_num(&inner[i + 1..]));
    ok.then_some(after)
}

/// The line for this limb's implicits, or the most-listed ones if poe.ninja
/// has none for exactly these.
fn viscera_prices(db: &PriceDb, lines: &[ItemLine], item: &Item) -> Vec<Price> {
    let want = item.mods.iter().map(|m| templatize(&m.text).0).collect::<Vec<_>>().join(" / ");
    if let Some(line) = lines.iter().find(|l| l.variant.as_deref() == Some(want.as_str())) {
        let mut price = line_price(db, line);
        price.label.clear(); // the panel already lists the mods
        return vec![price];
    }
    let mut sorted: Vec<&ItemLine> = lines.iter().collect();
    sorted.sort_by_key(|l| std::cmp::Reverse(l.listing_count.unwrap_or(0)));
    sorted.into_iter().take(MAX_PRICES).map(|l| line_price(db, l)).collect()
}

/// Same corruption state, closest level, then the highest quality bucket not
/// above the gem's own quality. A level no uncorrupted gem reaches, or
/// quality above 20% (21/20 or 20/23 with "Corrupted" not read), is a
/// corrupted one's.
fn best_gem<'a>(lines: &'a [ItemLine], item: &Item) -> Option<&'a ItemLine> {
    let level = item.gem_level.unwrap_or(1);
    let reaches = |corrupted: bool| {
        lines.iter().any(|l| l.corrupted.unwrap_or(false) == corrupted && l.gem_level.unwrap_or(1) >= level)
    };
    let corrupted = item.corrupted || item.quality > 20 || (!reaches(false) && reaches(true));
    let same_corruption: Vec<&ItemLine> = lines.iter().filter(|l| l.corrupted.unwrap_or(false) == corrupted).collect();
    let pool = if same_corruption.is_empty() { lines.iter().collect() } else { same_corruption };
    let closest = pool.iter().map(|l| l.gem_level.unwrap_or(1).abs_diff(level)).min()?;
    pool.into_iter().filter(|l| l.gem_level.unwrap_or(1).abs_diff(level) == closest).min_by_key(|l| {
        let q = l.gem_quality.unwrap_or(0);
        // Buckets at or below our quality first (closest wins), then above.
        if q <= item.quality { (0, item.quality - q) } else { (1, q - item.quality) }
    })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::item::parse;
    use crate::ninja::tests::{fixture_db, fixture_lines};
    use serde_json::Value;

    /// (label, chaos) of a found price list.
    fn prices(outcome: Outcome) -> Vec<(String, f64)> {
        match outcome {
            Outcome::Found { prices, .. } => prices.into_iter().map(|p| (p.label, p.chaos)).collect(),
            Outcome::NotFound(m) => panic!("not found: {m}"),
            Outcome::Unsupported(m) => panic!("unsupported: {m}"),
        }
    }

    fn look(text: &str) -> Vec<(String, f64)> {
        prices(lookup(&fixture_db(), &parse(text).expect("item text")))
    }

    /// The fixture line of `name` whose `field` is `value` (Null: absent).
    fn line(kind: &str, name: &str, pick: impl Fn(&Value) -> bool) -> Value {
        let lines: Vec<Value> = fixture_lines(kind, name).into_iter().filter(|l| pick(l)).collect();
        assert_eq!(lines.len(), 1, "{name}: want one line, fixture has {lines:?}");
        lines.into_iter().next().unwrap()
    }

    fn chaos(line: &Value) -> f64 {
        line["chaosValue"].as_f64().unwrap()
    }

    fn queen(sockets: &str) -> String {
        format!(
            "Item Class: Body Armours\nRarity: Unique\nQueen of the Forest\nDestiny Leather\n--------\n\
             Evasion Rating: 1200\n--------\nSockets: {sockets}\n--------\nItem Level: 84\n"
        )
    }

    fn wombgift(ilvl: u32) -> String {
        format!(
            "Item Class: Wombgifts\nRarity: Currency\nAncient Wombgift\n--------\nItem Level: {ilvl}\n\
             Requires 137 Hiveblood\n--------\nCan grow into a Unique item on the Genesis Tree\n"
        )
    }

    fn corpse(name: &str) -> String {
        format!(
            "Item Class: Corpses\nRarity: Currency\n{name}\n--------\nCorpse Level: 83\n\
             Monster Category: Construct\n--------\nItem Level: 83\n--------\nCyclones\nLacerates\n\
             Rains down blades\n--------\nRight click this item to create this corpse.\n"
        )
    }

    #[test]
    fn corpses_by_tier() {
        for name in ["Imperfect Dancing Sword", "Dancing Sword", "Perfect Dancing Sword"] {
            let want = chaos(&line("Corpse", name, |_| true));
            assert_eq!(look(&corpse(name)).iter().map(|p| p.1).collect::<Vec<_>>(), vec![want], "{name}");
        }
    }

    #[test]
    fn wombgifts_by_item_level() {
        let at = |level: u64| chaos(&line("Wombgift", "Ancient Wombgift", |l| l["levelRequired"] == level));
        assert_eq!(look(&wombgift(51)), vec![("ilvl 40+".to_string(), at(40))]);
        assert_eq!(look(&wombgift(75)), vec![("ilvl 75+".to_string(), at(75))]);
        assert_eq!(look(&wombgift(100)), vec![("ilvl 84+".to_string(), at(84))]);
        assert!(matches!(lookup(&fixture_db(), &parse(&wombgift(20)).unwrap()), Outcome::NotFound(_)));
    }

    fn valdo_map(name: &str, reward: &str) -> String {
        format!(
            "Item Class: Maps\nRarity: Rare\n{name}\nValdo Map\n--------\nMap Area: Malformation\n\
             Reward: {reward}\nAtlas Drops: +116% (augmented)\nItem Rarity: +26% (augmented)\n--------\n\
             Item Level: 100\n--------\nMonster Level: 84\n--------\nArea contains a Blight Encounter\n\
             Players in Area are 100% Delirious\n--------\nUnmodifiable\n"
        )
    }

    #[test]
    fn valdo_maps_by_reward() {
        let json: Value = serde_json::from_str(include_str!("../fixtures/ninja-valdo-map.json")).unwrap();
        let lines = json["lines"].as_array().unwrap();
        let reward = lines[0]["variant"].as_str().unwrap();
        let mut values: Vec<f64> = lines.iter().map(chaos).collect();
        values.sort_by(f64::total_cmp);
        let n = values.len();
        assert!(n >= 3, "the fixture keeps the reward with the most maps");
        let spread = vec![
            (format!("median of {n}"), values[(n - 1) / 2]),
            ("lowest".to_string(), values[0]),
            ("highest".to_string(), values[n - 1]),
        ];

        // Another map with that reward: what maps with it sell for.
        assert_eq!(look(&valdo_map("Nowhere Special", reward)), spread);
        // A listed one: its own price first.
        let own = &lines[n / 2];
        let mut want = vec![("this map".to_string(), chaos(own))];
        want.extend(spread);
        assert_eq!(look(&valdo_map(own["name"].as_str().unwrap(), reward)), want);

        let unknown = parse(&valdo_map("Nowhere Special", "Foil Nothing")).unwrap();
        assert!(matches!(lookup(&fixture_db(), &unknown), Outcome::NotFound(_)));
    }

    #[test]
    fn valdo_map_reward_unique() {
        // The reward as poe.ninja prices the plain unique, by variant, the
        // most listed first, with its week. Here no map with it is listed.
        let name = "Ralakesh's Impatience";
        let mut lines = fixture_lines("UniqueArmour", name);
        assert!(lines.len() >= 2, "the fixture keeps the unique's variants");
        lines.sort_by_key(|l| std::cmp::Reverse(l["listingCount"].as_u64().unwrap_or(0)));
        let want: Vec<_> = lines
            .iter()
            .map(|l| (format!("{name} ({})", l["variant"].as_str().unwrap()), chaos(l)))
            .take(MAX_PRICES)
            .collect();
        let text = valdo_map("Nowhere Special", &format!("Foil {name}"));
        assert_eq!(look(&text), want);
        let got = found_prices(&text);
        assert!(got[0].spark.is_some());
        assert!(got[0].history.as_deref().is_some_and(|h| h.starts_with("item:UniqueArmour:")));
    }

    #[test]
    fn inscribed_ultimatum_trade() {
        let ultimatum = |sacrifice: &str, reward: &str| {
            format!(
                "Item Class: Misc Map Items\nRarity: Currency\nInscribed Ultimatum\n--------\n\
                 Challenge: Survive\nArea Level: 69\nRequires Sacrifice: {sacrifice}\nReward: {reward}\n\
                 --------\nStalking Ruin III\nLessened Reach\n"
            )
        };
        // Doubled currency wins as much again as it takes.
        let fusing = fixture_db().exchange["Orb of Fusing"];
        let got = look(&ultimatum("Orb of Fusing x20", "Doubles sacrificed Currency"));
        assert_eq!(got, [("Wins Orb of Fusing x20".to_string(), fusing * 20.0)]);

        // A unique for a unique: the reward's price, then the sacrifice's.
        let got = look(&ultimatum("The Light of Meaning", "Ralakesh's Impatience"));
        let n = fixture_lines("UniqueArmour", "Ralakesh's Impatience").len().min(MAX_PRICES);
        assert!(got[..n].iter().all(|(label, _)| label.starts_with("Reward: Ralakesh's Impatience (")), "{got:?}");
        assert!(got[n..].iter().all(|(label, _)| label.starts_with("Sacrifice: The Light of Meaning")), "{got:?}");
        assert!(got.len() > n);

        let mirror = parse(&ultimatum("Mirrorable, Rare Item", "Item and Mirrored Copy")).unwrap();
        assert!(matches!(lookup(&fixture_db(), &mirror), Outcome::NotFound(_)));
    }

    #[test]
    fn experimented_bases() {
        let db = fixture_db();
        let amulet = |ilvl: Option<u32>| Item {
            rarity: "Rare".into(),
            name: Some("Gloom Pendant".into()),
            base: "Simplex Amulet".into(),
            item_level: ilvl,
            ..Default::default()
        };
        // Without an item level: the plain base's lowest one poe.ninja lists.
        let lowest = fixture_lines("BaseType", "Simplex Amulet")
            .into_iter()
            .filter(|l| l["variant"].is_null())
            .min_by_key(|l| l["levelRequired"].as_u64().unwrap())
            .unwrap();
        let p = experimented_price(&db, &amulet(None)).unwrap();
        assert_eq!(p.chaos, chaos(&lowest));
        assert_eq!(p.label, format!("ilvl {}", lowest["levelRequired"]));
        // With one: that item level's, whatever the item's rarity and mods.
        let at85 = line("BaseType", "Simplex Amulet", |l| l["variant"].is_null() && l["levelRequired"] == 85);
        assert_eq!(experimented_price(&db, &amulet(Some(85))).unwrap().chaos, chaos(&at85));
        // Not an experimented base.
        let regalia = Item { base: "Vaal Regalia".into(), ..amulet(None) };
        assert!(experimented_price(&db, &regalia).is_none());
        assert_eq!(EXPERIMENTED_BASES.len(), 40);
    }

    #[test]
    fn unique_by_links() {
        let unlinked = line("UniqueArmour", "Queen of the Forest", |l| l["links"].is_null());
        assert_eq!(look(&queen("G-G-G G-G G")), vec![(String::new(), chaos(&unlinked))]);
        for links in [5, 6] {
            let linked = line("UniqueArmour", "Queen of the Forest", |l| l["links"] == links);
            let sockets = if links == 5 { "G-G-G-G-G G" } else { "G-G-G-G-G-G" };
            assert_eq!(look(&queen(sockets)), vec![(format!("{links}L"), chaos(&linked))], "{links}L");
        }
    }

    /// A fixture line's mods as an item has them: each roll range at its
    /// low end.
    fn rolled_mods(l: &Value) -> Vec<String> {
        let mut out = Vec::new();
        for kind in ["implicitModifiers", "explicitModifiers", "mutatedModifiers"] {
            for m in l[kind].as_array().into_iter().flatten() {
                for text in m["text"].as_str().unwrap().lines() {
                    let (mut line, mut rest) = (String::new(), text);
                    while let Some(i) = rest.find('(') {
                        line.push_str(&rest[..i]);
                        let after = &rest[i + 1..];
                        match roll_range(after) {
                            Some(tail) => {
                                let inner = &after[..after.len() - tail.len() - 1];
                                let k = inner[1..].find('-').unwrap() + 1;
                                line.push_str(&inner[..k]);
                                rest = tail;
                            }
                            None => {
                                line.push('(');
                                rest = after;
                            }
                        }
                    }
                    line.push_str(rest);
                    out.push(line);
                }
            }
        }
        out
    }

    fn unique_text(name: &str, base: &str, sockets: &str, mods: &[String]) -> String {
        format!(
            "Item Class: Body Armours\nRarity: Unique\n{name}\n{base}\n--------\nSockets: {sockets}\n--------\n\
             Item Level: 84\n--------\n{}\n",
            mods.join("\n")
        )
    }

    #[test]
    fn unique_variant_by_mods() {
        // Each Foulborn mutation, and both, at every link count.
        let lines = fixture_lines("UniqueArmour", "Foulborn Queen of the Forest");
        assert_eq!(lines.len(), 9);
        for l in &lines {
            let sockets = match l["links"].as_u64() {
                Some(5) => "G-G-G-G-G G",
                Some(6) => "G-G-G-G-G-G",
                _ => "G-G-G G-G G",
            };
            let text = unique_text("Foulborn Queen of the Forest", "Destiny Leather", sockets, &rolled_mods(l));
            let label = l["variant"].as_str().unwrap();
            let label = match l["links"].as_u64() {
                Some(n) => format!("{label}, {n}L"),
                None => label.to_string(),
            };
            assert_eq!(look(&text), vec![(label, chaos(l))], "{text}");
        }
    }

    #[test]
    fn unique_alternative_mods() {
        // poe.ninja lists all 13 of The Light of Meaning's mods on one line:
        // the one this copy has is what tells it apart.
        let text = "Item Class: Jewels\nRarity: Unique\nThe Light of Meaning\nPrismatic Jewel\n--------\n\
                    Limited to: 1\nRadius: Large\n--------\nItem Level: 85\n--------\n\
                    { Unique Modifier \u{2014} Damage, Elemental, Cold }\n\
                    Passive Skills in Radius also grant 6% increased Cold Damage \u{2014} Unscalable Value\n";
        let item = parse(text).unwrap();
        let db = fixture_db();
        assert_eq!(alternative_mods(&db, &item), vec!["Passive Skills in Radius also grant 6% increased Cold Damage"]);

        // Kaom's Heart-like: the item has every mod its line lists.
        let line = fixture_lines("UniqueArmour", "Queen of the Forest").remove(0);
        let text = unique_text("Queen of the Forest", "Destiny Leather", "G-G G", &rolled_mods(&line));
        assert!(alternative_mods(&db, &parse(&text).unwrap()).is_empty());
    }

    #[test]
    fn unique_variant_with_a_missing_mod() {
        // The game no longer shows "-1 to Maximum Power Charges", which
        // poe.ninja still lists: the variant's other mod still picks it.
        let power = line("UniqueArmour", "Ralakesh's Impatience", |l| l["variant"] == "Power");
        let mods: Vec<String> = rolled_mods(&power).into_iter().filter(|m| !m.starts_with("-1 to Maximum")).collect();
        let text = unique_text("Ralakesh's Impatience", "Riveted Boots", "B-B-B-B", &mods);
        assert_eq!(look(&text), vec![("Power".to_string(), chaos(&power))]);

        // No mods to go by: every variant.
        let bare = unique_text("Ralakesh's Impatience", "Riveted Boots", "B-B-B-B", &[]);
        assert_eq!(look(&bare).len(), 3);
    }

    #[test]
    fn mod_patterns() {
        let matches = |ninja: &str, item: &str| {
            let (t, v) = templatize(item);
            mod_pattern(ninja).matches(&unsigned(&t), &v)
        };
        assert!(matches("+(15-25)% to Cold Resistance", "+18% to Cold Resistance"));
        assert!(matches("-(50-40) Physical Damage taken from Hits", "-44 Physical Damage taken from Hits"));
        assert!(matches("(-25--15)% reduced Mana Cost", "-20% reduced Mana Cost"));
        assert!(matches("+(-13-13)% to Chaos Resistance", "-5% to Chaos Resistance"));
        assert!(matches("+(-13-13)% to Chaos Resistance", "+5% to Chaos Resistance"));
        assert!(matches("Adds 50 to 70 Cold Damage to Spells", "Adds 50 to 70 Cold Damage to Spells"));
        assert!(!matches("Leftmost 4 Magic Utility Flasks", "Leftmost 3 Magic Utility Flasks"));
        assert!(!matches("+(15-25)% to Cold Resistance", "+18% to Fire Resistance"));
    }

    #[test]
    fn unidentified_unique_by_art() {
        let item = parse(
            "Item Class: Body Armours\nRarity: Unique\nSpidersilk Robe\n--------\nItem Level: 84\n--------\nUnidentified\n",
        )
        .unwrap();
        let mut db = fixture_db();
        // Without every unique's art, none can be ruled out.
        assert!(unique_arts(&db, &item).is_empty());

        // Foulborn uniques look like their originals.
        for line in db.uniques_by_base.get_mut("Spidersilk Robe").unwrap() {
            let art = line.name.trim_start_matches("Foulborn ").replace(' ', "");
            line.icon = Some(format!("https://web.poecdn.com/{art}.png"));
        }
        let arts: Vec<(String, Vec<String>)> = unique_arts(&db, &item);
        let names = |art: &str| arts.iter().find(|(url, _)| url.ends_with(&format!("/{art}.png"))).unwrap().1.clone();
        assert_eq!(arts.len(), 3);
        // In poe.ninja's order, which changes.
        let mut mantles = names("SoulMantle");
        mantles.sort();
        assert_eq!(mantles, ["Foulborn Soul Mantle", "Soul Mantle"]);
        assert_eq!(names("ReplicaCovenant"), ["Replica Covenant"]);

        // One unique: priced like an identified one.
        let Outcome::Found { title, prices: got } = unique_prices_named(&db, &item, &names("ReplicaCovenant")) else {
            panic!("not found")
        };
        assert_eq!(title, "Replica Covenant");
        let replica = line("UniqueArmour", "Replica Covenant", |l| l["links"].is_null());
        assert_eq!(got.iter().map(|p| (p.label.as_str(), p.chaos)).collect::<Vec<_>>(), [("", chaos(&replica))]);
        assert_eq!(got[0].unique, None); // nothing left to pick
        // Several: still named.
        let Outcome::Found { title, prices: got } = unique_prices_named(&db, &item, &names("SoulMantle")) else {
            panic!("not found")
        };
        assert_eq!(title, names("SoulMantle").join(" / "));
        // Most listed first, which changes: compared in name order.
        let mut rows: Vec<_> = got.iter().map(|p| (p.label.as_str(), p.chaos)).collect();
        rows.sort_by(|a, b| a.0.cmp(b.0));
        assert_eq!(
            rows,
            [
                (
                    "Foulborn Soul Mantle (Flamewood)",
                    chaos(&line("UniqueArmour", "Foulborn Soul Mantle", |l| l["links"].is_null()))
                ),
                ("Soul Mantle", chaos(&line("UniqueArmour", "Soul Mantle", |l| l["links"].is_null()))),
            ]
        );
        // Each row says which unique it is, to be picked from the panel.
        let mut picks: Vec<_> = got.iter().map(|p| p.unique.as_deref()).collect();
        picks.sort();
        assert_eq!(picks, [Some("Foulborn Soul Mantle"), Some("Soul Mantle")]);

        // Identified uniques have nothing to tell apart.
        let named =
            parse("Item Class: Body Armours\nRarity: Unique\nSoul Mantle\nSpidersilk Robe\n--------\nItem Level: 84\n")
                .unwrap();
        assert!(unique_arts(&db, &named).is_empty());
    }

    /// poe.ninja lists Pillars of Arun at Tier 7 and its Replica at Tier 16,
    /// with the same art: a Tier 16 one could be either.
    #[test]
    fn unidentified_unique_map_any_tier() {
        let item = parse(
            "Item Class: Maps\nRarity: Unique\nMap (Tier 16)\n--------\nMap Tier: 16\n--------\nItem Level: 85\n\
             --------\nMonster Level: 83\n--------\nUnidentified\n",
        )
        .unwrap();
        let mut db = fixture_db();
        for line in db.uniques_by_base.get_mut("Map").unwrap() {
            let art = line.name.trim_start_matches("Replica ").replace(' ', "");
            line.icon = Some(format!("https://web.poecdn.com/{art}.png"));
        }
        let arts = unique_arts(&db, &item);
        let pillars = &arts.iter().find(|(url, _)| url.ends_with("/PillarsofArun.png")).unwrap().1;
        assert_eq!(pillars, &["Pillars of Arun", "Replica Pillars of Arun"]);

        let Outcome::Found { title, prices: got } = unique_prices_named(&db, &item, pillars) else {
            panic!("not found")
        };
        assert_eq!(title, "Pillars of Arun / Replica Pillars of Arun");
        let price = |name: &str| chaos(&line("UniqueMap", name, |_| true));
        assert_eq!(
            got.iter().map(|p| (p.label.as_str(), p.chaos)).collect::<Vec<_>>(),
            [
                ("Pillars of Arun", price("Pillars of Arun")),
                ("Replica Pillars of Arun", price("Replica Pillars of Arun"))
            ]
        );
    }

    #[test]
    fn unidentified_unique_by_base() {
        let item = parse(
            "Item Class: Body Armours\nRarity: Unique\nSpidersilk Robe\n--------\nItem Level: 84\n--------\nUnidentified\n",
        )
        .unwrap();
        // poe.ninja happens to send lines most listed first; don't rely on it.
        let mut db = fixture_db();
        db.uniques_by_base.get_mut("Spidersilk Robe").unwrap().reverse();
        let got = prices(lookup(&db, &item));
        // Every unique on the base that isn't 5L/6L, most listed first, by name.
        let mut want: Vec<&ItemLine> =
            db.uniques_by_base["Spidersilk Robe"].iter().filter(|l| l.links.is_none()).collect();
        want.sort_by_key(|l| std::cmp::Reverse(l.listing_count.unwrap_or(0)));
        let want: Vec<(String, f64)> = want
            .iter()
            .take(MAX_PRICES)
            .map(|l| match &l.variant {
                Some(v) => (format!("{} ({v})", l.name), l.chaos_value),
                None => (l.name.clone(), l.chaos_value),
            })
            .collect();
        assert_eq!(got, want);
        assert_eq!(got.len(), MAX_PRICES);
    }

    fn arc(level: &str, quality: Option<u32>, corrupted: bool) -> Vec<(String, f64)> {
        let mut text = format!("Item Class: Skill Gems\nRarity: Gem\nArc\n--------\nLevel: {level}\n");
        if let Some(q) = quality {
            text += &format!("Quality: +{q}% (augmented)\n");
        }
        if corrupted {
            text += "--------\nCorrupted\n";
        }
        look(&text)
    }

    /// Imbued gems: by gem and built-in support, never a plain gem's price.
    #[test]
    fn imbued_gem_by_support() {
        let item = parse(crate::item::tests::AUTOEXERTION).unwrap();
        let lifetap = chaos(&line("ImbuedGem", "Autoexertion", |l| l["variant"] == "Lifetap"));
        assert_eq!(prices(lookup(&fixture_db(), &item)), vec![("imbued Lifetap".to_string(), lifetap)]);
        // A support poe.ninja has no line for on this gem.
        let other = crate::item::tests::AUTOEXERTION.replace("Lifetap", "Efficacy");
        assert!(matches!(lookup(&fixture_db(), &parse(&other).unwrap()), Outcome::NotFound(_)));
    }

    /// poe.ninja's grades: under 5 listings low, under 10 medium.
    #[test]
    fn confidence_by_count() {
        assert_eq!(Confidence::of(0), Some(Confidence::Low));
        assert_eq!(Confidence::of(4), Some(Confidence::Low));
        assert_eq!(Confidence::of(5), Some(Confidence::Medium));
        assert_eq!(Confidence::of(9), Some(Confidence::Medium));
        assert_eq!(Confidence::of(10), None);
        // By the listings the price is made from, not all of them.
        let db = fixture_db();
        let mut line = db.items["Arc"][0].clone();
        (line.listing_count, line.count) = (Some(12), Some(9));
        assert_eq!(line_price(&db, &line).confidence, Some(Confidence::Medium));
        // Without that count (PoE2), by the listings.
        (line.listing_count, line.count) = (Some(3), None);
        assert_eq!(line_price(&db, &line).confidence, Some(Confidence::Low));
        (line.listing_count, line.count) = (Some(40), Some(38));
        assert_eq!(line_price(&db, &line).confidence, None);
    }

    #[test]
    fn gem_variants() {
        let variant = |v: &str| {
            let l = line("SkillGem", "Arc", |l| l["variant"] == v);
            vec![(v.to_string(), chaos(&l))]
        };
        assert_eq!(arc("20 (Max)", Some(20), false), variant("20/20"));
        assert_eq!(arc("20 (Max)", None, false), variant("20"));
        assert_eq!(arc("21 (Max)", Some(20), true), variant("21/20c"));
        // "Corrupted" not read: no uncorrupted Arc is level 21.
        assert_eq!(arc("21 (Max)", Some(20), false), variant("21/20c"));
        // Only corruption takes quality above 20%.
        assert!(fixture_lines("SkillGem", "Arc").iter().all(|l| l["variant"] != "20/23"));
        assert_eq!(arc("20 (Max)", Some(23), false), variant("20/23c"));
        // No 20/22c line: the highest quality not above ours.
        assert_eq!(arc("20 (Max)", Some(22), true), variant("20/20c"));
        // A level poe.ninja doesn't list: the closest one.
        assert_eq!(arc("19", Some(20), false), variant("20/20"));
    }

    #[test]
    fn currency_stack() {
        let got = look("Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 3/20\n");
        let each = fixture_db().exchange["Divine Orb"];
        assert_eq!(got, vec![("each".to_string(), each), ("stack of 3".to_string(), each * 3.0)]);
    }

    fn found_prices(text: &str) -> Vec<Price> {
        match lookup(&fixture_db(), &parse(text).expect("item text")) {
            Outcome::Found { prices, .. } => prices,
            _ => panic!("no price for {text}"),
        }
    }

    #[test]
    fn weeks() {
        let db = fixture_db();
        // Currency: the exchange's week, on each and on the stack.
        let got =
            found_prices("Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 3/20\n");
        let week = db.exchange_spark.get("Divine Orb");
        assert!(week.is_some());
        assert!(got.iter().all(|p| p.spark.as_ref() == week), "{got:?}");
        assert!(got.iter().all(|p| p.history.as_deref() == Some("exchange:Currency:divine-orb")), "{got:?}");

        // A unique: its line's.
        let got = found_prices(&queen("G-G-G"));
        let want: Vec<_> = db.items["Queen of the Forest"]
            .iter()
            .filter(|l| l.links.is_none())
            .map(|l| (l.chaos_value, l.spark_line.clone()))
            .collect();
        for p in &got {
            assert!(want.contains(&(p.chaos, p.spark.clone())), "{p:?}");
        }
        assert!(got.iter().any(|p| p.spark.is_some()));
        assert!(got.iter().all(|p| p.history.as_deref().is_some_and(|h| h.starts_with("item:UniqueArmour:"))));

        // Valdo maps: only a map's own price has a week.
        let json: Value = serde_json::from_str(include_str!("../fixtures/ninja-valdo-map.json")).unwrap();
        let lines = json["lines"].as_array().unwrap();
        let own = &lines[lines.len() / 2];
        let got = found_prices(&valdo_map(own["name"].as_str().unwrap(), lines[0]["variant"].as_str().unwrap()));
        assert_eq!(got[0].label, "this map");
        assert!(got[1..].iter().all(|p| p.spark.is_none() && p.history.is_none()));
        assert!(got[0].history.as_deref().is_some_and(|h| h.starts_with("item:ValdoMap:")));
    }

    #[test]
    fn map_by_name() {
        let got = look("Item Class: Maps\nRarity: Normal\nNightmare Map\n--------\nItem Level: 84\n");
        let l = line("Map", "Nightmare Map", |_| true);
        assert_eq!(got, vec![(l["variant"].as_str().unwrap().to_string(), chaos(&l))]);
    }

    /// A Tier 16 map's text, `rarity` and its `implicit` (none if empty).
    fn tier16_map(rarity: &str, base: &str, implicit: &str) -> String {
        let name = if rarity == "Rare" { "Savage Path\n" } else { "" };
        let mods = if rarity == "Normal" {
            String::new()
        } else {
            "--------\n{ Prefix Modifier \"Savage\" (Tier: 1) — Damage }\n24(22-25)% increased Monster Damage\n\
             { Suffix Modifier \"of Endurance\" (Tier: 1) }\nMonsters gain an Endurance Charge on Hit\n"
                .to_string()
        };
        let implicit = if implicit.is_empty() {
            String::new()
        } else {
            format!("--------\n{{ Implicit Modifier }}\n{implicit} — Unscalable Value\n")
        };
        format!(
            "Item Class: Maps\nRarity: {rarity}\n{name}{base}\n--------\nItem Level: 83\n--------\n\
             Monster Level: 83\n{implicit}{mods}--------\nTravel to a Map of this tier or lower by using this in a \
             personal Map Device. Maps can only be used once.\n"
        )
    }

    fn base_look(text: &str) -> Vec<(String, f64)> {
        base_prices(&fixture_db(), &parse(text).expect("item text")).into_iter().map(|p| (p.label, p.chaos)).collect()
    }

    #[test]
    fn conqueror_and_guardian_maps() {
        let drox = line("Map", "Drox Map (Tier 16)", |_| true);
        let enslaver = line("Map", "The Enslaver Map (Tier 16)", |_| true);
        let shaper = line("Map", "Shaper Guardian Map", |_| true);
        let citadel = "Map contains Drox's Citadel";
        let occupied = "Map is occupied by The Enslaver";
        // The fragment the boss drops, from the exchange.
        let fragment = |name: &str| {
            let raw: Value = serde_json::from_str(include_str!("../fixtures/ninja-exchange-fragment.json")).unwrap();
            let id = raw["items"].as_array().unwrap().iter().find(|i| i["name"] == name).unwrap()["id"].clone();
            let line = raw["lines"].as_array().unwrap().iter().find(|l| l["id"] == id).unwrap().clone();
            (name.to_string(), line["primaryValue"].as_f64().unwrap())
        };
        let named = |l: &Value| (l["name"].as_str().unwrap().to_string(), chaos(l));
        let drox_prices = vec![named(&drox), fragment("Drox's Crest")];
        let enslaver_prices = vec![named(&enslaver), fragment("Fragment of Enslavement")];
        // White ones: their own line, not a plain Tier 16 map's.
        assert_eq!(look(&tier16_map("Normal", "Map (Tier 16)", citadel)), drox_prices);
        assert_eq!(look(&tier16_map("Normal", "Map (Tier 16)", occupied)), enslaver_prices);
        // Rare ones: those next to their trade filters.
        assert_eq!(base_look(&tier16_map("Rare", "Map (Tier 16)", citadel)), drox_prices);
        assert_eq!(base_look(&tier16_map("Magic", "Map (Tier 16)", occupied)), enslaver_prices);
        // A Shaper Guardian Map: its base and each guardian's fragment, as
        // the player picks the guardian.
        let shaper_prices: Vec<_> =
            std::iter::once(named(&shaper)).chain(SHAPER_FRAGMENTS.iter().map(|name| fragment(name))).collect();
        assert_eq!(look(&tier16_map("Normal", "Shaper Guardian Map", "")), shaper_prices);
        assert_eq!(base_look(&tier16_map("Rare", "Shaper Guardian Map", "")), shaper_prices);
        // A plain rare map: no poe.ninja price.
        assert_eq!(base_look(&tier16_map("Rare", "Map (Tier 16)", "")), vec![]);
        // The user's copy, with the citadel's reminder elided.
        assert_eq!(base_look(&tier16_map("Rare", "Map (Tier 16)", "Map contains Drox's Citadel(...)")), drox_prices);
        // A tier poe.ninja doesn't list: the fragment alone.
        assert_eq!(look(&tier16_map("Normal", "Map (Tier 15)", citadel)), vec![fragment("Drox's Crest")]);
    }

    #[test]
    fn blight_ravaged_map_by_name() {
        let got = look(
            "Item Class: Maps\nRarity: Normal\nBlight-ravaged Map (Tier 16)\n--------\nMap Tier: 16\n--------\n\
             Item Level: 83\n--------\nArea is infested with Fungal Growths\n",
        );
        let l = line("BlightRavagedMap", "Blight-ravaged Map (Tier 16)", |_| true);
        assert_eq!(got, vec![(l["variant"].as_str().unwrap().to_string(), chaos(&l))]);
    }

    pub(crate) const CHRONICLE: &str = "Item Class: Misc Map Items\nRarity: Currency\nChronicle of Atzoatl\n--------\n\
        Area Level: 83\n--------\nOpen Rooms:\nRoyal Forge (Tier 2)\nToxic Grove (Tier 3)\n\
        Hall of Champions (Tier 3)\nTreasury (Tier 2)\nJeweller's Workshop (Tier 1)\nAutomaton Lab (Tier 2)\n\
        Museum of Artefacts (Tier 3)\nHall of Offerings (Tier 2)\nEngineering Department (Tier 2)\nHalls\n\
        Obstructed Rooms:\nBreach Containment Chamber (Tier 2)\nApex of Atzoatl\n--------\n\
        \"The Vaal had little concern for the externalities of their engineering.\" - Icius Perandus\n--------\n\
        Right click this item to view the Temple of Atzoatl.\n";

    #[test]
    fn temple_by_its_best_rooms() {
        let item = parse(CHRONICLE).unwrap();
        assert_eq!(item.open_rooms.len(), 10);
        assert_eq!(item.open_rooms.first().map(String::as_str), Some("Royal Forge (Tier 2)"));
        assert_eq!(item.open_rooms.last().map(String::as_str), Some("Halls"));
        // Its open rooms poe.ninja has, best first: not the obstructed
        // Breach Containment Chamber or Apex of Atzoatl.
        let mut want: Vec<(String, f64)> = item
            .open_rooms
            .iter()
            .flat_map(|r| fixture_lines("IncursionTemple", r))
            .map(|l| (l["name"].as_str().unwrap().to_string(), chaos(&l)))
            .collect();
        assert!(want.len() > MAX_PRICES, "the fixture has too few of its rooms: {want:?}");
        want.sort_by(|a, b| b.1.total_cmp(&a.1));
        want.truncate(MAX_PRICES);
        let got = look(CHRONICLE);
        assert!(got.iter().all(|(room, _)| room != "Apex of Atzoatl"));
        // An open Apex is a room like the others.
        let open = CHRONICLE.replace("Halls\nObstructed Rooms:", "Apex of Atzoatl\nObstructed Rooms:");
        assert_ne!(open, CHRONICLE);
        let apex = chaos(&line("IncursionTemple", "Apex of Atzoatl", |_| true));
        // Tied with the last room shown, either may be.
        if apex != want[MAX_PRICES - 1].1 {
            assert_eq!(look(&open).iter().any(|(room, _)| room == "Apex of Atzoatl"), apex > want[MAX_PRICES - 1].1);
        }
        assert_eq!(look(CHRONICLE), want);
        assert_eq!(best_temple_room(&fixture_db(), &item), Some(want[0].0.as_str()));
    }

    fn crown(implicit: &str) -> String {
        format!(
            "Item Class: Viscera\nCoven Queen's Crown\n--------\nUpper Limb\n--------\nItem Level: 84\n--------\n\
             {{ Implicit Modifier }}\n{implicit}\n--------\n\
             Take this to the Wickerman in a town or hideout to attach it.\n"
        )
    }

    #[test]
    fn viscera_by_implicit() {
        let l = line("Viscera", "Coven Queen's Crown", |l| l["variant"] == "#% increased Intelligence");
        assert_eq!(look(&crown("12(10-15)% increased Intelligence")), vec![(String::new(), chaos(&l))]);
        // An implicit poe.ninja has no line for: the most listed ones.
        let got = look(&crown("+1 to Level of all Nonexistent Gems"));
        let mut lines = fixture_lines("Viscera", "Coven Queen's Crown");
        lines.sort_by_key(|l| std::cmp::Reverse(l["listingCount"].as_u64().unwrap_or(0)));
        let want: Vec<(String, f64)> =
            lines.iter().take(MAX_PRICES).map(|l| (l["variant"].as_str().unwrap().to_string(), chaos(l))).collect();
        assert_eq!(got, want);
    }

    fn fixture_chaos(kind: &str, base: &str, pick: impl Fn(&Value) -> bool) -> f64 {
        let json = match kind {
            "BaseType" => include_str!("../fixtures/ninja-base-type.json"),
            _ => include_str!("../fixtures/ninja-cluster-jewel.json"),
        };
        let v: Value = serde_json::from_str(json).unwrap();
        let line = v["lines"]
            .as_array()
            .unwrap()
            .iter()
            .find(|l| (l["baseType"] == base || l["name"] == base) && pick(l))
            .unwrap()
            .clone();
        chaos(&line)
    }

    fn regalia(rarity: &str, ilvl: u32, extra: &str) -> Vec<(String, f64)> {
        let text = format!(
            "Item Class: Body Armours\nRarity: {rarity}\nVaal Regalia\n--------\nItem Level: {ilvl}\n--------\n{extra}"
        );
        base_prices(&fixture_db(), &parse(&text).unwrap()).into_iter().map(|p| (p.label, p.chaos)).collect()
    }

    const FORBIDDEN_FLAME: &str = "Item Class: Jewels\nRarity: Unique\nForbidden Flame\nCrimson Jewel\n--------\n\
        Limited to: 1\n--------\nRequirements:\nClass:: Witch\n--------\nItem Level: 85\n--------\n\
        Allocates Essence Glutton if you have the matching modifier on Forbidden Flesh\n--------\n\
        The minds of those studied utterly by the Cleansing Fire\ncontinue to think and dream and beg for silence...\n\
        --------\nPlace into an allocated Jewel Socket on the Passive Skill Tree. Right click to remove from the Socket.\n\
        --------\nCorrupted\n";

    /// Forbidden Flame and Flesh: by the passive they allocate, each its own.
    #[test]
    fn forbidden_jewel_by_passive() {
        let flame = chaos(&line("ForbiddenJewel", "Essence Glutton", |l| l["variant"] == "Forbidden Flame"));
        assert_eq!(look(FORBIDDEN_FLAME), vec![("Essence Glutton".to_string(), flame)]);
        let flesh_text = FORBIDDEN_FLAME
            .replace("\nForbidden Flame\n", "\nForbidden Flesh\n")
            .replace("on Forbidden Flesh", "on Forbidden Flame");
        let flesh = chaos(&line("ForbiddenJewel", "Essence Glutton", |l| l["variant"] == "Forbidden Flesh"));
        assert_eq!(look(&flesh_text), vec![("Essence Glutton".to_string(), flesh)]);
        // A passive poe.ninja has no line for: no price, not the jewel's
        // line for every passive.
        let other = FORBIDDEN_FLAME.replace("Essence Glutton", "Nine Lives");
        assert!(matches!(lookup(&fixture_db(), &parse(&other).unwrap()), Outcome::NotFound(_)));
    }

    const SCREAMS: &str = "Item Class: Belts\nRarity: Unique\nScreams of the Desiccated\nLeather Belt\n--------\n\
        Requirements:\nLevel: 56\n--------\nItem Level: 86\n--------\n+38 to maximum Life (implicit)\n--------\n\
        Players have Acceleration Shrine Buff while affected by no Flasks\n+25 to Intelligence\n\
        +33% to Chaos Resistance\n";

    /// Screams of the Desiccated: by its shrine buffs.
    #[test]
    fn shrine_belt_by_its_buffs() {
        let pick = |variant: &str| chaos(&line("ShrineBelt", "Screams of the Desiccated", |l| l["variant"] == variant));
        assert_eq!(look(SCREAMS), vec![("Acceleration".to_string(), pick("Acceleration"))]);
        let two =
            SCREAMS.replace("Flasks\n+25", "Flasks\nPlayers have Massive Shrine Buff while affected by no Flasks\n+25");
        assert_eq!(look(&two), vec![("Acceleration, Massive".to_string(), pick("Acceleration, Massive"))]);
    }

    /// Scrying Orbs: by their map area.
    #[test]
    fn scrying_orb_by_map_area() {
        let orb = |area: &str| {
            format!(
                "Item Class: Stackable Currency\nRarity: Currency\nScrying Orb\n--------\nMap Area: {area}\n--------\n\
                 Scries a Map on your Atlas\n--------\nRight click on this item then left click a Map on your Atlas.\n"
            )
        };
        let item = parse(&orb("Desert Spring")).unwrap();
        assert_eq!(item.map_area.as_deref(), Some("Desert Spring"));
        let Outcome::Found { title, prices } = lookup(&fixture_db(), &item) else { panic!("no price") };
        assert_eq!(title, "Scrying Orb (Desert Spring)");
        assert_eq!(prices[0].chaos, chaos(&line("ScryingOrb", "Desert Spring", |_| true)));
        assert!(matches!(lookup(&fixture_db(), &parse(&orb("Nowhere")).unwrap()), Outcome::NotFound(_)));
    }

    /// Ducats and Enshrouding Crystals: priced like currency.
    #[test]
    fn ducats_and_crystals() {
        let db = fixture_db();
        for (json, class) in [
            (include_str!("../fixtures/ninja-exchange-ducat.json"), "Stackable Currency"),
            (include_str!("../fixtures/ninja-exchange-crystal.json"), "Stackable Currency"),
        ] {
            let raw: Value = serde_json::from_str(json).unwrap();
            let name = raw["items"][0]["name"].as_str().unwrap();
            let text = format!("Item Class: {class}\nRarity: Currency\n{name}\n--------\nStack Size: 1/10\n");
            let Outcome::Found { prices, .. } = lookup(&db, &parse(&text).unwrap()) else { panic!("{name}: no price") };
            assert!((prices[0].chaos - raw["lines"][0]["primaryValue"].as_f64().unwrap()).abs() < 1e-9, "{prices:?}");
        }
    }

    /// PoE2's unique relics, as uniques.
    #[test]
    fn poe2_unique_relic() {
        let db = crate::ninja::tests::poe2_fixture_db();
        let raw: Value = serde_json::from_str(include_str!("../fixtures/poe2/ninja-unique-relics.json")).unwrap();
        // Built from a trade listing's mods.
        let text = "Item Class: Relics\nRarity: Unique\nThe Last Flame\nIncense Relic\n--------\nItem Level: 82\n\
            --------\nZarokh, the Temporal drops Temporalis\nDamage taken cannot be Absorbed\nMaximum Honour is 1\n\
            Cannot be used with Trials below level 80\nThis item is destroyed when applied to a Trial\n--------\n\
            Place this item on the Relic Altar at the start of the Trial of the Sekhemas\n";
        let Outcome::Found { prices, .. } = lookup(&db, &parse(text).unwrap()) else { panic!("no price") };
        let divines = raw["lines"][0]["primaryValue"].as_f64().unwrap();
        assert_eq!(prices.len(), 1, "{prices:?}");
        assert!((prices[0].divine - divines).abs() < 1e-9, "{prices:?}");
    }

    /// PoE2's Precursor Tablets: by base and rarity. A white one on its
    /// own, the others next to their trade filters.
    #[test]
    fn poe2_tablet_by_rarity() {
        let db = crate::ninja::tests::poe2_fixture_db();
        let raw: Value = serde_json::from_str(include_str!("../fixtures/poe2/ninja-precursor-tablets.json")).unwrap();
        let want = |rarity: &str| {
            raw["lines"].as_array().unwrap().iter().find(|l| l["variant"] == rarity).unwrap()["primaryValue"]
                .as_f64()
                .unwrap()
        };
        let tablet = |rarity: &str| {
            parse(&format!(
                "Item Class: Tablet\nRarity: {rarity}\nDelirium Tablet\n--------\nItem Level: 79\n--------\n\
                 Adds a Mirror of Delirium to a Map\n10 uses remaining (implicit)\n"
            ))
            .unwrap()
        };
        let Outcome::Found { prices, .. } = lookup(&db, &tablet("Normal")) else { panic!("no price") };
        assert_eq!(prices[0].label, "any normal");
        assert!((prices[0].divine - want("Normal")).abs() < 1e-9, "{prices:?}");
        let rare = base_prices(&db, &tablet("Rare"));
        assert_eq!(rare.len(), 1);
        assert!((rare[0].divine - want("Rare")).abs() < 1e-9, "{rare:?}");
        // A magic one's base is in its name.
        let magic = parse(
            "Item Class: Tablet\nRarity: Magic\nElevated Delirium Tablet of the Exile\n--------\n\
             Item Level: 79\n--------\nAdds a Mirror of Delirium to a Map\n10 uses remaining (implicit)\n",
        )
        .unwrap();
        assert_eq!(magic.base, "Elevated Delirium Tablet of the Exile");
        let magic = base_prices(&db, &magic);
        assert_eq!(magic.len(), 1);
        assert!((magic[0].divine - want("Magic")).abs() < 1e-9, "{magic:?}");
    }

    /// PoE2's Forgemarks and Bloodmarks: priced like currency.
    #[test]
    fn poe2_forgemark() {
        let db = crate::ninja::tests::poe2_fixture_db();
        let raw: Value = serde_json::from_str(include_str!("../fixtures/poe2/ninja-exchange-forgemarks.json")).unwrap();
        let name = raw["items"][0]["name"].as_str().unwrap();
        let text = format!("Item Class: Stackable Currency\nRarity: Currency\n{name}\n--------\nStack Size: 1/10\n");
        let Outcome::Found { prices, .. } = lookup(&db, &parse(&text).unwrap()) else { panic!("{name}: no price") };
        // In exalted, by its own reply's rate.
        let exalted =
            raw["lines"][0]["primaryValue"].as_f64().unwrap() * raw["core"]["rates"]["exalted"].as_f64().unwrap();
        assert!((prices[0].chaos - exalted).abs() < 1e-6, "{prices:?}");
    }

    /// A lineage support gem is priced by the currency exchange.
    #[test]
    fn poe2_lineage_gem() {
        let db = crate::ninja::tests::poe2_fixture_db();
        let json = include_str!("../fixtures/poe2/ninja-exchange-lineage.json");
        let raw: serde_json::Value = serde_json::from_str(json).unwrap();
        let divines = raw["lines"][0]["primaryValue"].as_f64().unwrap();
        let mut item = crate::item::parse(include_str!("../fixtures/poe2/items/lineage-support-gem.txt")).unwrap();
        assert_eq!((item.rarity.as_str(), item.base.as_str()), ("Gem", "Arjun's Medal"));
        assert!(is_exchange_gem(&db, &item));
        let Outcome::Found { prices, .. } = lookup(&db, &item) else { panic!("no price for Arjun's Medal") };
        assert_eq!(prices.len(), 1, "{prices:?}");
        assert!((prices[0].divine - divines).abs() < 1e-6, "{prices:?}");
        assert_eq!(prices[0].history.as_deref(), Some("exchange:LineageSupportGems:arjuns-medal"));
        // The exchange takes no corrupted ones: those get a trade search.
        item.corrupted = true;
        assert!(!is_exchange_gem(&db, &item));
    }

    #[test]
    fn poe2_unique_by_base() {
        let db = crate::ninja::tests::poe2_fixture_db();
        let raw: serde_json::Value =
            serde_json::from_str(include_str!("../fixtures/poe2/ninja-unique-armours.json")).unwrap();
        let per_divine = raw["core"]["rates"]["exalted"].as_f64().unwrap();
        let line = |base: &str| {
            raw["lines"]
                .as_array()
                .unwrap()
                .iter()
                .find(|l| l["name"] == "Black Sun Crest" && l["baseType"] == base)
                .cloned()
        };
        for base in ["Wrapped Greathelm", "Runemastered Wrapped Greathelm"] {
            let Some(want) = line(base) else { continue };
            let text =
                format!("Item Class: Helmets\nRarity: Unique\nBlack Sun Crest\n{base}\n--------\nItem Level: 80\n");
            let Outcome::Found { prices, .. } = lookup(&db, &crate::item::parse(&text).unwrap()) else {
                panic!("no price for Black Sun Crest on {base}")
            };
            let divines = want["primaryValue"].as_f64().unwrap();
            assert_eq!(prices.len(), 1, "{base}: {prices:?}");
            assert!((prices[0].divine - divines).abs() < 1e-9, "{base}: {prices:?}");
            assert!((prices[0].chaos - divines * per_divine).abs() < 1e-6, "in exalted: {prices:?}");
        }
    }

    #[test]
    fn base_type_by_level_and_influence() {
        let plain = fixture_chaos("BaseType", "Vaal Regalia", |l| l["levelRequired"] == 86 && l["variant"].is_null());
        assert_eq!(regalia("Normal", 87, ""), vec![("ilvl 86+".to_string(), plain)]);
        let hunter =
            fixture_chaos("BaseType", "Vaal Regalia", |l| l["levelRequired"] == 85 && l["variant"] == "Hunter");
        assert_eq!(regalia("Normal", 85, "Hunter Item\n"), vec![("ilvl 85 Hunter".to_string(), hunter)]);
        // Not a plain base: no base price.
        assert!(regalia("Normal", 85, "Corrupted\n").is_empty());
        assert!(regalia("Magic", 85, "").is_empty());
        assert!(regalia("Normal", 81, "").is_empty());
    }

    #[test]
    fn cluster_by_enchant_passives_and_bracket() {
        let jewel = |ilvl: u32, passives: u32| {
            let text = format!(
                "Item Class: Jewels\nRarity: Normal\nLarge Cluster Jewel\n--------\nItem Level: {ilvl}\n--------\n\
                 Adds {passives} Passive Skills (enchant)\n2 Added Passive Skills are Jewel Sockets (enchant)\n\
                 Added Small Passive Skills grant: 10% increased Spell Damage (enchant)\n"
            );
            base_prices(&fixture_db(), &parse(&text).unwrap())
                .into_iter()
                .map(|p| (p.label, p.chaos))
                .collect::<Vec<_>>()
        };
        let want = fixture_chaos("ClusterJewel", "Large Cluster Jewel", |l| {
            l["name"] == "10% increased Spell Damage" && l["variant"] == "8 passives" && l["levelRequired"] == 75
        });
        // Item level 80 sells in the 75+ bracket.
        assert_eq!(jewel(80, 8), vec![("ilvl 75+".to_string(), want)]);
        assert!(jewel(80, 7).is_empty());
    }

    #[test]
    fn not_priced() {
        let db = fixture_db();
        let rare = parse("Item Class: Rings\nRarity: Rare\nDoom Loop\nSapphire Ring\n--------\nItem Level: 84\n--------\n+60 to maximum Life\n").unwrap();
        assert!(matches!(lookup(&db, &rare), Outcome::Unsupported(_)));
        let unknown = parse(
            "Item Class: Body Armours\nRarity: Unique\nNo Such Unique\nDestiny Leather\n--------\nItem Level: 84\n",
        )
        .unwrap();
        assert!(matches!(lookup(&db, &unknown), Outcome::NotFound(m) if m.contains("No Such Unique")));
    }
}
