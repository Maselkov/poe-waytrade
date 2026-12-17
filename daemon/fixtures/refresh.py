#!/usr/bin/env python3
"""Re-captures the API replies the daemon's tests run against, trimmed to
what the tests use. Run it from anywhere; it writes next to itself:

    python3 daemon/fixtures/refresh.py          # PoE1's and PoE2's
    python3 daemon/fixtures/refresh.py --poe2   # PoE2's only (fixtures/poe2/)

then `cargo test`. A test that fails afterwards means poe.ninja or the trade
site changed something the daemon relies on (or the market moved: prices in
assertions are read from the fixtures, not hard-coded, where possible).

Makes about a dozen requests: a few to poe.ninja, two data requests, one
search and one fetch on pathofexile.com. Listings keep only their price and
time; sellers' accounts are dropped.
"""

import json
import pathlib
import time
import urllib.parse
import urllib.request

OUT = pathlib.Path(__file__).resolve().parent
UA = "poe-waytrade-daemon/tests (personal price-check overlay)"
NINJA = "https://poe.ninja/poe1/api"
TRADE = "https://www.pathofexile.com/api/trade"
NINJA2 = "https://poe.ninja/poe2/api"
TRADE2 = "https://www.pathofexile.com/api/trade2"
# PoE2's exchange currencies the tests use.
CURRENCIES2 = {"exalted", "divine", "chaos", "alch", "regal", "annul", "vaal", "mirror", "transmute", "aug"}
# PoE2 stat texts the tests' items use (fixtures/poe2/items), in every
# group. PoE2's have no "+".
STAT_TEXTS2 = {
    "#% increased Physical Damage",
    "# to Armour",
    "# to Armour (Local)",
    "#% increased Armour",
    "#% increased Armour (Local)",
    "#% increased Armour, Evasion and Energy Shield",
    "# to Accuracy Rating",
    "# to Accuracy Rating (Local)",
    "#% to Critical Hit Chance",
    "# to Spirit",
    "# to Level of all Spell Skills",
    # Relics' (the "sanctum" group), one also an explicit stat.
    "#% increased maximum Honour",
    "#% to Honour Resistance",
    "#% increased maximum Life",
    "# metre to Dodge Roll distance",
    "Monsters deal #% increased Damage",
    "An additional Room is revealed on the Trial Map",
    "+# total maximum Life",
    "+#% total Elemental Resistance",
    # Tablets': their uses, and a Ritual Tablet's implicit and a mod.
    "# uses remaining (Tablets)",
    "Adds Ritual Altars to a Map \n# use remaining",
    "Monsters Sacrificed at Ritual Altars in Map grant #% increased Tribute",
}

# The exchange currencies the tests price things in.
CURRENCIES = {"chaos", "divine", "alch", "exalted", "mirror", "alt", "chance", "fusing", "jew", "chrome", "vaal",
              "regal", "scour", "gcp", "chisel", "regret", "annul", "blessed", "transmute", "aug"}

# The fragments of the tests' conqueror's, Elder guardian's and Shaper
# guardian's maps (any of the Shaper's four).
FRAGMENTS = {"Drox's Crest", "Fragment of Enslavement", "Fragment of the Phoenix", "Fragment of the Minotaur",
             "Fragment of the Hydra", "Fragment of the Chimera"}

# A Mercenary Warrant's skills and supports (trade.rs's warrant test).
MERCENARY_TEXTS = {"Abyssal Spray", "Greater Pierce (Tier 3)", "Critical Chance (Tier 2)", "Flame Dash",
                   "Greater Cooldown Recovery (Tier 3)"}

# Stat texts the tests' items use (trade.rs RING), in every group, and the
# pseudo totals trade.rs looks up by name.
STAT_TEXTS = {
    "+# to maximum Life",
    "+# to maximum Mana",
    "+#% to Cold Resistance",
    "+#% to Fire Resistance",
    "+# to Strength",
    "+# to Intelligence",
    "+# to Dexterity and Intelligence",
    "#% increased Rarity of Items found",
    "+# total maximum Life",
    "+#% total Elemental Resistance",
    "+#% total to Chaos Resistance",
    "+# total maximum Mana",
    "+# total to Strength",
    "+# total to Dexterity",
    "+# total to Intelligence",
    # Cluster jewels, anointments and eldritch implicits (option stats and
    # pseudo tiers).
    "Adds # Passive Skills",
    "# Added Passive Skills are Jewel Sockets",
    "Added Small Passive Skills grant: 10% increased Spell Damage",
    "Added Small Passive Skills grant: 12% increased Damage with Bows\n"
    "Added Small Passive Skills grant: 12% increased Damage Over Time with Bow Skills",
    "Allocates Charisma",
    "Searing Exarch Implicit Modifier (#)",
    "Eater of Worlds Implicit Modifier (#)",
    # Texts with more than one stat: a tincture's and a flask's, and alike
    # stats searched as either.
    "#% increased effect",
    "#% increased Cooldown Recovery Rate",
    "Regenerate # Energy Shield per second",
    "Melee Weapon Damage Penetrates #% Elemental Resistances",
    # Stats with fixed numbers in their text.
    "#% chance to gain Onslaught for 4 seconds on Kill",
    "Gain Unholy Might for 4 seconds on Critical Strike",
    # A conqueror's citadel and an Elder guardian, on a map.
    "Map contains Drox's Citadel",
    "Map is occupied by The Enslaver",
    # Veiled affixes, searched by their name.
    "Catarina's Veiled",
    "of Aisling's Veil",
    # An imbued gem's built-in support (trade.rs's imbued gem test).
    "Supported by Level 1 Lifetap",
    # An Inscribed Ultimatum's trial modifiers (trade.rs's ultimatum test).
    "Choking Miasma",
    "Blistering Cold IV",
    "Totem of Costly Might",
    "Lessened Reach",
    "Escalating Damage Taken",
    "Occasional Impotence",
    # A Sanctum relic's mods.
    "Gain # Aureus Coins at the start of the Sanctum",
    "An additional Room is revealed on the Sanctum Map",
}

# Fields the daemon doesn't read and that only make the files big.
DROP = {"icon", "image", "lowConfidenceSparkLine", "flavourText", "tradeInfo", "tradeFilter"}
# Mod lists: kept (as their texts) only for uniques, whose variants they tell apart.
MODS = ("implicitModifiers", "explicitModifiers", "mutatedModifiers")


def get(url, body=None):
    time.sleep(0.5)  # be polite
    req = urllib.request.Request(url, data=body and json.dumps(body).encode(), headers={"User-Agent": UA})
    if body:
        req.add_header("Content-Type", "application/json")
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.load(resp)


def save(name, value):
    (OUT / name).parent.mkdir(exist_ok=True)
    (OUT / name).write_text(json.dumps(value, indent=1, ensure_ascii=False) + "\n")
    print(f"wrote {name}")


def slim(d, mods=False):
    out = {k: v for k, v in d.items() if k not in DROP and k not in MODS}
    if mods:
        out |= {k: [{"text": m["text"]} for m in d[k]] for k in MODS if d.get(k)}
    return out


def main():
    index = get(f"{NINJA}/data/index-state")
    leagues = [lg["name"] for lg in index["economyLeagues"]]
    save("ninja-index-state.json", {"economyLeagues": [{"name": n} for n in leagues]})
    league = next(n for n in leagues if "Hardcore" not in n and "Ruthless" not in n and n != "Standard")
    q = urllib.parse.quote(league)

    ex = get(f"{NINJA}/economy/exchange/current/overview?league={q}&type=Currency")
    save("ninja-exchange-currency.json", {
        "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
        "lines": [slim(line) for line in ex["lines"] if line["id"] in CURRENCIES],
        "items": [slim(i) for i in ex["items"] if i["id"] in CURRENCIES],
    })

    # The fragments a conqueror's or guardian's map drops.
    ex = get(f"{NINJA}/economy/exchange/current/overview?league={q}&type=Fragment")
    ids = {i["id"] for i in ex["items"] if i["name"] in FRAGMENTS}
    save("ninja-exchange-fragment.json", {
        "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
        "lines": [slim(line) for line in ex["lines"] if line["id"] in ids],
        "items": [slim(i) for i in ex["items"] if i["id"] in ids],
    })

    # Exchange categories priced like currency, by name: one of each.
    for kind, name in [("Ducat", "ninja-exchange-ducat.json"), ("EnshroudingCrystal", "ninja-exchange-crystal.json")]:
        ex = get(f"{NINJA}/economy/exchange/current/overview?league={q}&type={kind}")
        ids = {line["id"] for line in ex["lines"][:1]}
        save(name, {
            "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
            "lines": [slim(line) for line in ex["lines"] if line["id"] in ids],
            "items": [slim(i) for i in ex["items"] if i["id"] in ids],
        })

    for kind, name, keep in [
        ("UniqueArmour", "ninja-unique-armour.json",
         lambda line: line["name"] in ("Queen of the Forest", "Foulborn Queen of the Forest", "Ralakesh's Impatience")
         or line.get("baseType") == "Spidersilk Robe"),
        # Pillars of Arun's lines name different tiers but share their art.
        ("UniqueMap", "ninja-unique-map.json",
         lambda line: "Pillars of Arun" in line["name"] or line["name"] == "Cortex"),
        # The Light of Meaning: one line for its 13 alternative mods.
        ("UniqueJewel", "ninja-unique-jewel.json", lambda line: line["name"] == "The Light of Meaning"),
        ("SkillGem", "ninja-skill-gem.json", lambda line: line["name"] == "Arc"),
        # Conquerors' and Elder guardians' maps by their implicit, the Shaper
        # guardians' by base, and a plain map they mustn't be priced as.
        ("Map", "ninja-map.json",
         lambda line: line["name"] in ("Nightmare Map", "Drox Map (Tier 16)", "The Enslaver Map (Tier 16)",
                                       "Shaper Guardian Map", "Map (Tier 16)")),
        ("Viscera", "ninja-viscera.json", lambda line: line["name"] == "Coven Queen's Crown"),
        ("ClusterJewel", "ninja-cluster-jewel.json",
         lambda line: line["name"] in ("10% increased Spell Damage", "Minions deal 10% increased Damage")),
        ("BaseType", "ninja-base-type.json",
         lambda line: line["name"] in ("Vaal Regalia", "Simplex Amulet")),
        ("Wombgift", "ninja-wombgift.json", lambda line: line["name"] == "Ancient Wombgift"),
        # Corpses: a line per tier, each by its full name.
        ("Corpse", "ninja-corpse.json", lambda line: line["name"].endswith("Dancing Sword")),
        ("BlightRavagedMap", "ninja-blight-ravaged-map.json",
         lambda line: line["name"] == "Blight-ravaged Map (Tier 16)"),
        # Temples: a line per room, every one.
        ("IncursionTemple", "ninja-incursion-temple.json", lambda line: True),
        # Forbidden Flame and Flesh: a line per passive they allocate.
        ("ForbiddenJewel", "ninja-forbidden-jewel.json",
         lambda line: line["name"] in ("Essence Glutton", "Liege of the Primordial")),
        # Screams of the Desiccated: a line per shrine buff or two.
        ("ShrineBelt", "ninja-shrine-belt.json",
         lambda line: line["variant"] in ("Acceleration", "Diamond", "Acceleration, Massive")),
        # Scrying Orbs: a line per map area.
        ("ScryingOrb", "ninja-scrying-orb.json", lambda line: line["name"] in ("Desert Spring", "Strand")),
        # Imbued gems: a line per gem and built-in support. The tests'
        # Autoexertion's (item.rs), and a few to tell it apart from.
        ("ImbuedGem", "ninja-imbued-gem.json",
         lambda line: line["name"] == "Autoexertion" and line["variant"] in ("Lifetap", "Inspiration")
         or line["name"] == "Fireball" and line["variant"] == "Lifetap"),
    ]:
        ov = get(f"{NINJA}/economy/stash/current/item/overview?league={q}&type={kind}")
        mods = kind.startswith("Unique") or kind == "ShrineBelt"
        lines = [slim(line, mods=mods) for line in ov["lines"] if keep(line)]
        # Viscera have a line per implicit: the most listed are enough.
        lines.sort(key=lambda line: -(line.get("listingCount") or 0))
        save(name, {"lines": lines[:12]} if kind == "Viscera" else {"lines": lines})
        if kind == "UniqueArmour":
            # A line's whole history (history.rs): the most listed one's.
            line = max(lines, key=lambda line: line.get("listingCount") or 0)
            save("ninja-item-history.json",
                 get(f"{NINJA}/economy/stash/current/item/history?league={q}&type={kind}&id={line['id']}"))

    # A currency's history: the pairs of its details.
    details = get(f"{NINJA}/economy/exchange/current/details?league={q}&type=Currency&id=divine-orb")
    save("ninja-exchange-details.json", {"pairs": details["pairs"]})

    # Valdo maps: a line per map listed. Those of the reward with the most.
    ov = get(f"{NINJA}/economy/stash/current/item/overview?league={q}&type=ValdoMap")
    rewards = [line["variant"] for line in ov["lines"]]
    reward = max(set(rewards), key=rewards.count)
    save("ninja-valdo-map.json", {"lines": [slim(line) for line in ov["lines"] if line["variant"] == reward]})

    stats = get(f"{TRADE}/data/stats")
    # Chronicles of Atzoatl: every room ("Has Room: Halls"), open or obstructed.
    save("trade-stats.json", {"result": [
        {"id": g["id"], "label": g["label"], "entries": [
            e for e in g["entries"]
            if e["text"] in (MERCENARY_TEXTS if g["id"] == "mercenary" else STAT_TEXTS)
            or (g["id"] == "pseudo" and e["text"].startswith("Has Room: "))]}
        for g in stats["result"]
    ]})
    items = get(f"{TRADE}/data/items")
    save("trade-items.json", {"result": [
        {"id": g["id"], "label": g["label"], "entries": [
            e for e in g["entries"]
            if e.get("type") == "Arc" or e.get("text") == "Mercenary Warrant (Chaplain of the Well)"]}
        for g in items["result"] if g["id"] in ("gem", "map")
    ]})
    static = get(f"{TRADE}/data/static")
    save("trade-static.json", {"result": [
        {"id": g["id"], "label": g.get("label"), "entries": [e for e in g["entries"] if e["id"] in CURRENCIES]}
        for g in static["result"] if g["id"] == "Currency"
    ]})

    # A plain, busy search: cheap rare Sapphire Rings with life.
    search = get(f"{TRADE}/search/{q}", {
        "query": {"status": {"option": "securable"}, "type": "Sapphire Ring",
                  "filters": {"type_filters": {"filters": {"rarity": {"option": "rare"}}}},
                  "stats": [{"type": "and", "filters": [{"id": "pseudo.pseudo_total_life", "value": {"min": 60}}]}]},
        "sort": {"price": "asc"},
    })
    hashes = search["result"][:10]
    save("trade-search.json", {"id": search["id"], "complexity": search.get("complexity"), "result": hashes,
                               "total": search["total"], "inexact": search.get("inexact", False)})
    # Named in the fetch, the search's pseudo total comes with each item
    # (pseudoMods), as the daemon asks for it.
    fetched = get(f"{TRADE}/fetch/{','.join(hashes)}?query={search['id']}&pseudos[]=pseudo.pseudo_total_life")
    entries = []
    for e in fetched["result"]:
        item = {k: v for k, v in e["item"].items() if k != "icon"}
        item.get("extended", {}).pop("text", None)
        listing = {"indexed": e["listing"]["indexed"], "price": e["listing"]["price"]}
        entries.append({"id": e["id"], "listing": listing, "item": item})
    save("trade-fetch.json", {"result": entries})


def main_poe2():
    index = get(f"{NINJA2}/data/index-state")
    # "indexed" isn't whether a league has prices: the current league can
    # be false.
    leagues = [lg["name"] for lg in index["economyLeagues"]]
    save("poe2/ninja-index-state.json", {"economyLeagues": [{"name": n} for n in leagues]})
    league = next(n for n in leagues if not n.startswith(("HC ", "Hardcore")) and n != "Standard")
    q = urllib.parse.quote(league)

    ex = get(f"{NINJA2}/economy/exchange/current/overview?league={q}&type=Currency")
    save("poe2/ninja-exchange-currency.json", {
        "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
        "lines": [slim(line) for line in ex["lines"] if line["id"] in CURRENCIES2],
        "items": [slim(i) for i in ex["items"] if i["id"] in CURRENCIES2],
    })

    # A lineage support gem: a gem priced by the exchange.
    ex = get(f"{NINJA2}/economy/exchange/current/overview?league={q}&type=LineageSupportGems")
    save("poe2/ninja-exchange-lineage.json", {
        "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
        "lines": [slim(line) for line in ex["lines"] if line["id"] == "arjuns-medal"],
        "items": [slim(i) for i in ex["items"] if i["id"] == "arjuns-medal"],
    })

    # Uniques: one on two bases (plain and Runemastered), and one listed once.
    ov = get(f"{NINJA2}/economy/stash/current/item/overview?league={q}&type=UniqueArmours")
    keep = [line for line in ov["lines"] if line["name"] in ("Black Sun Crest", "Atziri's Step")]
    save("poe2/ninja-unique-armours.json", {
        "core": slim(ov["core"]) | {"items": [slim(i) for i in ov["core"].get("items", [])]},
        "lines": [slim(line, mods=True) for line in keep],
    })
    # Relics' uniques, and Precursor Tablets: a line per base and rarity.
    for kind, name, wanted in [
        ("UniqueSanctumRelics", "poe2/ninja-unique-relics.json", lambda line: line["name"] == "The Last Flame"),
        ("PrecursorTablets", "poe2/ninja-precursor-tablets.json", lambda line: line["name"] == "Delirium Tablet"),
    ]:
        ov = get(f"{NINJA2}/economy/stash/current/item/overview?league={q}&type={kind}")
        save(name, {
            "core": slim(ov["core"]) | {"items": [slim(i) for i in ov["core"].get("items", [])]},
            "lines": [slim(line, mods=True) for line in ov["lines"] if wanted(line)],
        })
    ex = get(f"{NINJA2}/economy/exchange/current/overview?league={q}&type=Forgemarks")
    ids = {line["id"] for line in ex["lines"][:1]}
    save("poe2/ninja-exchange-forgemarks.json", {
        "core": slim(ex["core"]) | {"items": [slim(i) for i in ex["core"].get("items", [])]},
        "lines": [slim(line) for line in ex["lines"] if line["id"] in ids],
        "items": [slim(i) for i in ex["items"] if i["id"] in ids],
    })
    # Histories (history.rs): Atziri's Step's has days missing.
    step = next(line for line in keep if line["name"] == "Atziri's Step")
    save("poe2/ninja-item-history.json",
         get(f"{NINJA2}/economy/stash/current/item/history?league={q}&type=UniqueArmours&id={step['id']}"))
    details = get(f"{NINJA2}/economy/exchange/current/details?league={q}&type=Currency&id=divine-orb")
    save("poe2/ninja-exchange-details.json", {"pairs": details["pairs"]})

    static = get(f"{TRADE2}/data/static")
    save("poe2/trade-static.json", {"result": [
        {"id": g["id"], "label": g.get("label"), "entries": [e for e in g["entries"] if e["id"] in CURRENCIES2]}
        for g in static["result"] if g["id"] == "Currency"
    ]})
    stats = get(f"{TRADE2}/data/stats")
    save("poe2/trade-stats.json", {"result": [
        {"id": g["id"], "label": g["label"], "entries": [e for e in g["entries"] if e["text"] in STAT_TEXTS2]}
        for g in stats["result"]
    ]})
    filters = get(f"{TRADE2}/data/filters")
    save("poe2/trade-filters.json", {"result": [
        {"id": g["id"], "filters": [{"id": f["id"]} for f in g["filters"]]} for g in filters["result"]
    ]})


if __name__ == "__main__":
    import sys
    if "--poe2" not in sys.argv:
        main()
    main_poe2()
