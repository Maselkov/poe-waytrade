# Using Waytrade

The details behind each feature. For installing and the hotkeys, see the
[README](../README.md).

- [Hotkeys](#hotkeys)
- [What gets priced](#what-gets-priced)
- [Trade search](#trade-search)
- [Map check](#map-check)
- [Map roller](#map-roller)
- [Item displays](#item-displays)
- [Stash scroll](#stash-scroll)
- [Path of Exile 2](#path-of-exile-2)
- [Settings](#settings)
- [Environment variables](#environment-variables)

## Hotkeys

The game keeps the keyboard (the panel is part of its window), so it sees
your hotkeys too. Pick combinations PoE doesn't use. That's also why there's
no Esc to close a panel. Hotkeys are physical keys: on a non-US layout, a
hotkey stays on the same key, and its label names the US key there.

- **Quick look (Ctrl+D)** closes as soon as you move the mouse away. To use
  the panel, keep holding Ctrl and move onto it; it then stays until the
  mouse leaves it with Ctrl released.
- **Locked panel (Ctrl+Alt+D)** stays open until you click its × or click
  anywhere in the game.
- **Ctrl+C**, if turned on in the settings (off by default), opens a quick
  look on your own copy of an item.

The panel opens next to PoE's inventory when you check an item there, or
next to the stash for items on the left half of the screen.

## What gets priced

From poe.ninja:

- Currency, fragments, essences, divination cards, omens, oils, fossils,
  tattoos, threads, Ducats, Enshrouding Crystals, PoE2's Forgemarks and
  Bloodmarks and other Currency Exchange items. These prices come from
  the in-game Currency Exchange, where currency actually trades.
- Uniques, including 5L/6L, and the variant the item's mods match (Foulborn
  mutations, Ralakesh's Impatience's charges, Mageblood's flask count,
  Screams of the Desiccated's shrine buffs). PoE2's unique relics too.
- Forbidden Flame and Flesh, by the passive they allocate.
- Unidentified uniques, recognised by their art when several uniques share
  the base, so you get that unique's own price ("matched by art"). If no art
  matches clearly (on the ground, where items show no art, say), you get
  every unique on that base.
- Skill gems, by level, quality and corruption. Imbued gems by their
  built-in support (fetched hourly), alongside their trade search.
- PoE2's lineage support gems, by their Currency Exchange price. A corrupted
  one also gets a trade search.
- Maps, Blight-ravaged maps, invitations and beasts. A conqueror's or Elder
  guardian's map ("Map contains Drox's Citadel") is priced by its own
  poe.ninja line, with the fragment its boss drops shown next to it. A
  Shaper Guardian Map shows all four Shaper fragments.
- Valdo maps, by their reward, with the reward unique's own prices.
- Inscribed Ultimatums, by what winning gains: a doubled sacrifice's worth,
  or the reward and sacrifice uniques.
- Chronicles of Atzoatl, by their open rooms (not obstructed ones, the Apex
  included): the best rooms' prices, as poe.ninja prices a temple by each
  room it has open. The panel also lists the open rooms as trade filters,
  with the most valuable one ticked.
- Wickerman limbs (Viscera), matched by their implicits.
- Sanctum and Trial of the Sekhemas relics, matched by all their mods.
- Corpses, by tier, and Wombgifts, by item level bracket.
- Scrying Orbs, by their map area.
- PoE2's Precursor Tablets, by base and rarity: a white one on its own, a
  magic or rare one next to its trade filters.
- White and magic cluster jewels, by enchant, passive count and item level
  bracket.
- Plain bases of item level 82+, by item level and influences.

A price from few listings gets poe.ninja's own warning, a "!" before it:
yellow for medium confidence (under 10 listings behind the price), red for
low (under 5). Hover it for what it means.

White maps, invitations and waystones have no mods to judge, so Ctrl+D opens
them on their price rather than the map check.

### Price history

Each poe.ninja price comes with its last week: a graph and the change over
the week. One item gets a large graph under its price; several prices
(variants, an unidentified unique's candidates) each get a small one in
their row. Hover a graph for a day's price. A week with missing days, or a
low-confidence price, is drawn dashed; one with fewer than three days
gets no graph. Click the change under the large graph to see the last 30
days or the whole league, and again to go back.

Hover a price, on the card or in the listings, for what it's worth in the
other currencies, and poe.ninja's exchange rates: a Divine Orb in chaos
(PoE2: in exalted and in chaos, and a Chaos Orb in exalted), and a Mirror of
Kalandra in divines for an item worth a tenth of one or more. A currency's
own page shows them all under its name.

Click poe.ninja's price on the card to see it in another currency, converted
by those rates ("≈ 4.8 chaos"): as priced, then in the small unit, PoE2's
chaos, and divines; the choice holds for the next checks. For what sellers
ask in another currency, click the listings' "Price" header (see below).

## Trade search

Rare and magic items, identified uniques (alongside their poe.ninja price,
which ignores rolls), skill gems, Mercenary Warrants and anything else
without a fixed price get filters for the official trade site:

- **Rare and magic items:** life, mana, attributes and resistances from any
  mod (crafted ones included) become totals. Only total life and the
  resistance totals start ticked. Other mods are listed unticked.
- **Identified uniques:** one filter per mod that rolls, unticked. Fixed mods
  are left out, except where they set copies apart (The Light of Meaning's
  one of 13, a catalysed fixed mod, a veiled mod), which are ticked. The
  search finds the unique by name.
- **Skill gems:** gem level (ticked at max level) and quality (ticked from
  16%, or 20% on a transfigured gem), with matching corruption. Level and
  quality are minimums, since a better gem listed for less is competition.
  Imbued gems are searched by their built-in support.
- **Weapons:** physical/elemental DPS, attack speed and critical strike
  chance.
- **Armour:** armour, evasion, energy shield, ward and block (unticked),
  scaled to 20% quality the way the trade site searches them. Body armour
  with no life mod gets an unticked "No life modifiers" filter.
- **Flasks:** quality, ticked above 20%.
- **Links:** 5- and 6-links get a links filter, ticked except on a rare
  5-link. An unlinked 6-socket gets a sockets filter.
- **Maps:** a conqueror's or Elder guardian's map is searched by that
  implicit, ticked. A Valdo map by its reward, ticked.
- **Inscribed Ultimatums:** what it gives and what it takes, ticked; its
  challenge, area level and trial mods unticked.
- **Mercenary Warrants:** by build, with each skill and support as an
  unticked filter.

Mods that are one of a list rather than a number are searched exactly and
ticked: a cluster jewel's added small passives, an anointment, Forbidden
Flame/Flesh's notable. Searing Exarch and Eater of Worlds items get a filter
for their implicit's tier. Veiled mods are searched by whose veil they are.
Catalysed mods are searched at their boosted value, marked with a "+20%"
badge.

You can also pick "Any Ring" or the exact base, and whether corrupted items
count. Uniques, gems and the Base item preset start on the item's own
corruption state. Other items start on Any, since their price is in their
mods.

An unidentified item gets an **Unidentified** chip. It starts off (any
listing); turned on, the search finds only unidentified ones, for uniques
bought as a gamble on their rolls, like Watcher's Eye. An unidentified
unique whose art was recognised is searched by name, like an identified one.

**Base item:** unfinished bases with crafting value (fractured, synthesised,
influenced, cluster or magic jewels, or item level 82+, without crafted mods,
corruption or 20% quality) get a **Base item** button. It searches the exact
base with a minimum item level, the fractured/synthesised/influence flags,
fractured mods, enchants, implicits and, on magic items, tier 1–2 mods. Any
non-unique 5- or 6-link gets it too, with the links ticked. White and magic
ones open on it, since they're worth their links and base.

### Filter values

Each filter's minimum starts 10% of the mod's range below your roll (you can
change this in the settings). A roll at the top of its tier starts at exactly
that value, marked with a gold star. Waytrade copies items with PoE's advanced
description, so each mod's tier shows next to its value (T1 gold, T2 silver,
T3 bronze). Fractured mods count in the totals and also get a filter of their
own.

- **Click a row** to tick it.
- **Drag the slider** under it. The left handle sets the minimum and the
  right one the maximum (none at the far right).
- **Scroll the wheel** over its value. Each filter's value is split into a
  minimum half and a maximum half, and the wheel moves the half under the
  pointer one step. Stepping the maximum to the top of the range leaves no
  maximum.
- **Click a half to type into it.** The overlay takes the keyboard from the
  game while you type, so digits don't drink flasks. Tab moves to the next
  value, Shift+Tab back. A typed value ticks its filter. Enter applies it and
  searches; clicking anywhere else in the panel applies it too. Esc or a
  click in the game cancels. Typing needs a compositor with layer-shell (KDE
  Plasma, Sway, Hyprland and other wlroots ones, COSMIC). On GNOME and
  gamescope, use the wheel and sliders.

### Searching

Nothing is searched until you press **Search**, since every search counts
against GGG's rate limit. By default a search counts only **instant
buyout** listings, which can't be price-fixed (the settings can add
in-person sellers, or any listing), and only listings priced in **chaos or
divines** (PoE2: exalted or divines), since odd currencies are mostly bait.
Click the listings' **Price** header to cycle the currency: chaos or
divines, chaos only, divines only, any (PoE2: exalted or divines, exalted
only, divines only, chaos only, any); right-click goes back. It searches
again once you stop clicking. A single currency is for this item only, since the next one may
have no fair listings in it; the other choices are kept for the next items.

The results show:

- An estimate: the middle of the cheapest quarter of the listings, so a
  single lowball doesn't set it. A listing that has sat unsold for a day
  caps it, since nothing priced above that is selling.
- The listings, grouped by price, with how long ago they were listed.
  Hovering a listing shows the item.

**Open on trade site** sits next to Search at all times and opens the search
as the filters are now in your browser, unticked ones included (unticked,
ready to tick). It doesn't count against the rate limit. If you change a
filter after a search, the results are marked out of date until you search
again.

## Map check

Maps, invitations, heist contracts and blueprints with mods open the map
check:

- A one-line verdict at the top, such as "1 deadly mod · 1 warning ·
  5 unmarked". Unmarked mods are counted so they don't get skimmed past.
- The map's Atlas Drops, rarity, pack size and "More ..." bonuses. Atlas
  Drops, rarity and pack size also show what your atlas tree's increased
  effect of Explicit Modifiers makes of them, e.g. "+75% → +102%".
- Its poe.ninja price. For a rare map, that's the white map's price.
- Its mods. Click a mod to cycle it through deadly → warning → good →
  unmarked.

Marks are kept per profile (I/II/III). Reflect, no regen, less recovery,
−max res, cannot leech, player curses and a few others come pre-marked.

**Price check** switches to the map's trade search: the map's base ("Map
(Tier 16)") and blight, with its More currency/scarabs/maps/cards bonuses
ticked and its pack size and rarity unticked. **Map check** switches back.
Each view keeps its state, and switching locks the panel. Expedition
logbooks open on their price, with the map check one click away.

### Atlas tree bonus

The settings page's Map check tab has your atlas tree's "increased effect of
Explicit Modifiers on your Maps": a flat %, a % per Thread and a % per
modifier (10, 5 and 2 to start), as the game's summary of your atlas stats
lists them, and how many different Threads you use. Each profile has its
own, for the atlas tree you use with it. The tooltip doesn't include this
bonus. The result is an estimate: rounded down, and a total that partly
comes from elsewhere (quality, implicits) is scaled whole.

## Map roller

**Alt+D** opens a panel with stash searches for rolling maps, the way
[poe.re](https://poe.re) builds them, from the map check's marks. Both
searches light up the maps that pass:

- **Safe** lights maps with none of the profile's **deadly** mods, whatever
  their numbers.
- **Ready** lights maps with no deadly mods *and* at least every ticked
  minimum: Atlas Drops, Item Rarity, Pack Size.

A button pastes its search into the game and closes the panel: it presses
Ctrl+F, Ctrl+A and Ctrl+V, and puts your clipboard back afterwards. Open your
stash (or the map device) first. Pressing **Alt+D** again with the panel open
repeats the last search, for checking the stash after each batch of
currency. **Copy** only puts the last search on the clipboard.

- **Profile I/II/III:** the map check's profiles. Mark deadly mods in the map
  check.
- **Minimums:** tick a property and set its minimum with − / +, the mouse
  wheel, or a click to type it. The minimum is the number on the map's
  tooltip. Under it is what your atlas tree bonus makes of it on a six-mod
  map. Each profile keeps its own.
- The game's search takes at most 250 characters. The status line shows a
  search's length once it gets close, in red over the limit.

Each deadly mod is matched by a short piece of its text that no other map mod
has (from a list of every PoE1 map mod), and mods that share one use it
together. A rare map's random name isn't in that list, so rarely a name can
contain a piece and that map shows grey too.

## Item displays

Some displays show items in tooltips that can't be copied with Ctrl+C.
Waytrade reads them off the screen instead and puts a price tag above each
one, which follows the tooltip as you move. The most valuable one in sight
gets a gold border. Only English game clients are supported.

- The text is read with [ocrs](https://github.com/robertknight/ocrs), and
  names are matched against every item the trade site knows, so a misread
  letter doesn't matter.
- Uniques, currency, gems (by level, quality and corruption) and bases are
  priced from poe.ninja. Facetor's Lens is priced with a trade search for its
  stored experience. Rare Thief's Trinkets get a trade search with their
  mods; Heist's other rares are below.
- A tooltip partly covered by another one is read again from later frames
  until its name and enough of the rest show, and every display is read a
  couple more times after it's priced. A tag hides while its tooltip is fully
  covered and comes back with it.
- Price tags follow their tooltips exactly: each frame, the GPU finds every
  tooltip in it (a compute shader, about 0.15 ms of GPU time) and the tag is
  drawn there. Setting "Price tags follow by" to CPU (General tab) uses
  the older tracking instead: no GPU work, but tags trail a frame or two.
- **Ctrl+Alt+F** starts it anywhere, or stops it.

### Vaults

The displays in Zealot's, Arkhon's, Scholar's and Machinist's Vaults are
found by the stone pillars on either side of their title plate ("Forbidden
Reliquary"). Pricing starts by itself when you enter one of those vaults and
stops when you leave; it knows from the game's log (`logs/Client.txt` in the
game's folder).

### Heist

Curio Displays (the reward rooms of contracts and Grand Heist wings) are
found by their "Curio Display" title plate. Heist maps are long and mostly
combat, so there it starts **idle**: it looks for a display once a second
and tracks nothing. As soon as one is in view it runs at full speed, and 5
seconds after the last one leaves the screen it's idle again. Displays seen
in the last 10 minutes get their price back at once.

- It knows it's in Heist from the game's own id for the area, so the
  Laboratory and Mansion maps don't count.
- How rares are priced: a Thief's Trinket by its mods; an experimented base
  by its poe.ninja base price (by item level when the tooltip shows it); a
  rare with a Heist enchant by its type and the enchants that have a number
  ("8% increased Explicit Mana Modifier magnitudes", not "Has no Green
  Sockets"); any other rare by its mods.
- A rare is remembered by its name and base for the area: each read adds the
  mods it saw, and the price is for everything seen so far.
- Hold Alt over the displays (advanced mod descriptions) for the item level,
  which experimented bases are priced by.

### OCR models

The OCR models (about 12 MB, CC BY-SA 4.0) come with the package, in
`/usr/share/poe-waytrade/ocrs/`. A build without them downloads them on first
use to `~/.cache/poe-waytrade/ocrs/`. Set `POE_WAYTRADE_OCR_MODELS` to a
folder that has `text-detection.onnx` and `text-recognition.onnx` to use your
own.

### When a display isn't tagged

- `poe-waytrade-daemon scan <screenshot.png>` reads the displays in a
  screenshot without the game.
- Set `POE_WAYTRADE_SCAN_SAVE=<folder>` in the launch options: Ctrl+Alt+F
  then saves the next frame there (instead of turning pricing off). A frame
  with the display on screen is what's needed to teach it a new kind of
  display.
- If tags jump or go missing, add `POE_WAYTRADE_TRACK_LOG=1` along with
  `POE_WAYTRADE_LOG`: the log then has every tracking step and the GPU's
  timings. A short recording of the moment and that log are what's needed to
  look into it.

## Stash scroll

Ctrl + mouse wheel works like the game's own Ctrl + wheel over the stash, but
anywhere on the screen:

- Each notch down presses Right (the next tab), and each notch up presses
  Left.
- Over the stash itself the game already does this, so the overlay leaves
  those notches alone.
- The game still sees the wheel. Since you're holding Ctrl, it also sees
  Ctrl+Right and Ctrl+Left.
- On a touchpad, two-finger scrolling counts as a notch about every 30
  pixels.

Turn it off on the settings page's Hotkeys tab.

## Path of Exile 2

- **Copying:** the overlay sends Ctrl+Alt+C, PoE2's advanced copy, with the
  mod tiers and ranges.
- **Prices** are in Exalted Orbs below a Divine Orb. poe.ninja's PoE2 prices
  cover currency, runes, essences, omens, uncut gems, Soul Cores and the
  like, and uniques. Rares, waystones and the rest get a trade search on
  PoE2's trade site, with rune and desecrated mods, Spirit and rune sockets
  as filters. Rune sockets start ticked on exceptional bases (more sockets
  than the item class normally gets) and corrupted items.
- **Base item:** like Exiled Exchange 2, a base has crafting value from
  item level 67 (66 for wands and staves), with more than 20% quality, or
  as an exceptional base, besides fractured items and magic jewels. A magic
  item's Base item search finds only magic items, so rares with the same
  totals from several mods don't set its price. Its item level is searched
  up to 82 (81 for wands and staves), past which no better mods roll
  (unticked for charms, left out for jewels), and quality over 20% is
  searched too. On a fractured magic item only the fractured mod starts
  ticked. Waystones and relics don't get Base item.
- **Waystone check:** waystones open the map check, with its own marks for
  PoE2's waystone mods. Its settings tab is called "Waystone check".
- **Runeshape Combinations:** the panel can't be copied, so with it open,
  the price check key reads it off the screen and tags each reward with its
  price, for the whole row ("3x Greater Orb of Transmutation" is three's
  worth). The most valuable is outlined; "?" has no poe.ninja price. The
  tags go when the panel closes.
- PoE2 has no item displays and no map roller (its search is for PoE1's
  maps).

PoE2 gets a daemon of its own (on the socket `@poe-waytrade-poe2`), with its
settings in `~/.config/poe-waytrade/poe2/` and its log in
`~/.local/state/poe-waytrade/daemon-poe2.log`. systemd's socket serves PoE1
only, so for PoE2 the launcher always starts the daemon. The launcher tells
the games apart by Steam's app id; `POE_WAYTRADE_GAME=poe1|poe2` overrides
it.

## Settings

**Ctrl+Alt+S**, or the gear at the top left of a panel. Changes apply at
once. On the Hotkeys tab, click a key, then press the new combination. A key
without Ctrl or Alt gets a warning, since the game sees it too, and choosing
a combination another action uses swaps the two.

Settings (the map roller's choices included) are stored in
`~/.config/poe-waytrade/settings.json`, and map marks in
`~/.config/poe-waytrade/map-mods.json`. A few have no place on the settings
page: the vault list, the automatic start and the game log's path are
`auto_watch_areas`, `auto_watch` and `client_log`.

## Environment variables

Put these before `waytrade` in the Steam launch options. They take
precedence over the settings page.

| Variable | Effect |
|---|---|
| `POE_LEAGUE` | League to price in |
| `POE_WAYTRADE_UI_SCALE` | Scales the whole UI |
| `POE_WAYTRADE_SCALE` | Overrides the pixel-per-logical-unit ratio, if clicks land in the wrong place under fractional scaling |
| `POE_WAYTRADE_HDR_NITS` | With HDR on, how bright the overlay's white is in nits, 50 to 2000 (default: the desktop's SDR white, or 203) |
| `POE_WAYTRADE_HDR` | `hdr10`, `scrgb` or `off`: overrides HDR detection, if the overlay's colours are wrong with HDR on or off |
| `POE_WAYTRADE_GAME` | `poe1` or `poe2`: overrides the game the launcher picks |
| `POE_WAYTRADE_CHROMIUM` | The Chromium or Chrome binary for trade searches (default: the first on `PATH`) |
| `POE_WAYTRADE_OCR_MODELS` | A folder with your own OCR models |
| `POE_WAYTRADE_LOG` | A file for the overlay's log |
| `POE_WAYTRADE_DEBUG` | `1`: a debug window showing focus, the last key and the clipboard state |
| `POE_WAYTRADE_TRACK_LOG` | `1`: item display tracking steps and GPU timings in the log |
| `POE_WAYTRADE_SCAN_SAVE` | A folder: Ctrl+Alt+F saves the next frame there |
