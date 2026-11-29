#!/usr/bin/env python3
"""Rewrites poe1-map-mods.txt, the map roller's list of every line a PoE1
map can show, from RePoE-fork's export of the game data
(https://repoe-fork.github.io). Run it after a patch that changes map mods,
then `cargo test`:

    python3 daemon/data/refresh_map_mods.py

Three requests, about 30 MB. The roller picks the shortest piece of a deadly
mod's text that no other line contains, so a line missing here could be
matched by mistake; the more complete the list, the safer the regex.

Lines are written the way mapcheck::mod_key() keys a mod: numbers (and
ranges) as "#", no sign before them.
"""

import json
import pathlib
import re
import urllib.request

OUT = pathlib.Path(__file__).resolve().parent / "poe1-map-mods.txt"
BASE = "https://repoe-fork.github.io"
UA = "poe-waytrade-daemon/map-mods (personal overlay)"

# Spawn tags of mods that only roll on other area items.
NOT_MAPS = {"expedition_logbook", "secret_area"}

# Lines maps show besides their mods. Stash search matches all of an item's
# text, so a token must miss these too.
EXTRA = [
    "Item Class: Maps",
    "Rarity: Normal",
    "Rarity: Magic",
    "Rarity: Rare",
    "Rarity: Unique",
    "Map Tier: #",
    "Map (Tier #)",
    "Atlas Drops: #% (augmented)",
    "Item Quantity: #% (augmented)",
    "Item Rarity: #% (augmented)",
    "Monster Pack Size: #% (augmented)",
    "More Maps: #% (augmented)",
    "More Currency: #% (augmented)",
    "More Scarabs: #% (augmented)",
    "More Divination Cards: #% (augmented)",
    "Quality: #% (augmented)",
    "Item Level: #",
    "Monster Level: #",
    "Corrupted",
    "Unidentified",
    "Mirrored",
    "Split",
    "Delirium Reward Type: #",
    "Players in Area are #% Delirious",
    "Area is influenced by the Originator's Memories",
    "Area is influenced by The Shaper",
    "Area is influenced by The Elder",
    "Area is influenced by The Searing Exarch",
    "Area is influenced by The Eater of Worlds",
    "Map is occupied by The Constrictor",
    "Map is occupied by The Enslaver",
    "Map is occupied by The Eradicator",
    "Map is occupied by The Purifier",
    "Map is occupied by Drox, the Warlord",
    "Map is occupied by Baran, the Crusader",
    "Map is occupied by Veritania, the Redeemer",
    "Map is occupied by Al-Hezmin, the Hunter",
    "Travel to this Map by using it in a personal Map Device. Maps can only be used once.",
    "Travel to a Map of this tier or lower by using this in a personal Map Device. Maps can only be used once.",
]


def get(name):
    req = urllib.request.Request(f"{BASE}/{name}", headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.load(r)


def key(line):
    """mapcheck::mod_key(): "(14-17)% increased" -> "#% increased"."""
    line = re.sub(r"\[(?:[^|\]]*\|)?([^\]]*)\]", r"\1", line)  # wiki links
    line = re.sub(r"\(-?\d+(?:\.\d+)?--?\d+(?:\.\d+)?\)", "#", line)
    line = re.sub(r"\d+(?:\.\d+)?", "#", line)
    return line.replace("+#", "#").replace("-#", "#").strip()


def main():
    lines = set(EXTRA)
    for mod in get("mods.min.json").values():
        if mod["domain"] != "area" or mod["generation_type"] not in ("prefix", "suffix"):
            continue
        tags = {w["tag"].strip() for w in mod["spawn_weights"] if w["weight"] > 0}
        if tags and tags <= NOT_MAPS:
            continue
        lines.update(key(line) for line in mod.get("text", "").split("\n") if line.strip())
    for base in get("base_items.min.json").values():
        if base["item_class"] == "Map" and base.get("release_state") != "unreleased":
            lines.add(base["name"])
    lines.discard("")
    OUT.write_text("".join(f"{line}\n" for line in sorted(lines)))
    print(f"{OUT}: {len(lines)} lines")


if __name__ == "__main__":
    main()
