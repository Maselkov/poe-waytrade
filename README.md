# Waytrade

In-game price checks for Path of Exile and Path of Exile 2 on Linux, for
when the game runs as a native Wayland client.

Hover an item, press **Ctrl+D** (**Ctrl+\`** in PoE2), and a panel opens
next to it with the item's price: poe.ninja for currency, uniques, gems, maps
and other priced items, and a ready-made trade search for rares. Maps and
PoE2's waystones get a check for dangerous mods.

<p align="center">
  <img src="docs/media/heist-curio-displays.webp" alt="Price tags following Heist curio displays as the player walks past them" width="100%">
  <br>
  <em>Heist curio displays priced on sight, with tags that follow their tooltips.</em>
</p>

## Features

- **Price check on Ctrl+D:** poe.ninja prices for currency, uniques
  (unidentified ones recognised by their art), gems, maps, cluster jewels,
  high item level bases and more, with a graph of the price's last week.
- **Trade search for rares:** filters built from the item's mods, with tier
  markers and sliders, searched only when you press Search and shown
  in the panel.
- **Map check:** deadly, warning and good mods marked at a glance, with
  profiles you can edit.
- **Map roller:** stash searches for each step of rolling maps (no deadly
  mods before exalting; no deadly mods and enough Atlas Drops, rarity and
  pack size after), pasted into the game's search for you.
- **Vault reliquaries and Heist curio displays priced on screen:** the
  tooltips can't be copied, so Waytrade reads them and tags each one with its
  price.
- **PoE2's Runeshape Combinations priced on request:** with the panel open,
  press the price check key (Ctrl+D) to tag each reward with what the whole
  row is worth. Nothing is read until you press it.
- **Stash scroll:** Ctrl + mouse wheel switches stash tabs from anywhere.
- **Open on wiki:** the hovered item's page on the wiki, one key away.

<table>
  <tr>
    <td width="50%" valign="top"><img src="docs/media/trade-search-poe1.webp" alt="Trade search for a rare staff, with physical DPS, attack speed and mod filters, and listings with their pDPS"></td>
    <td width="50%" valign="top"><img src="docs/media/trade-search-poe2.webp" alt="Trade search for rare boots in Path of Exile 2, priced in Exalted Orbs, with a rune sockets filter"></td>
  </tr>
  <tr>
    <td align="center"><em>Trade search for a rare in PoE1…</em></td>
    <td align="center"><em>…and in PoE2</em></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/media/unique-price.webp" alt="A Foulborn unique's poe.ninja price with a graph of its last week, up 192%"></td>
    <td width="50%" valign="top"><img src="docs/media/map-check.webp" alt="Map check marking a map's deadly, warning and good mods, with Atlas Drops, rarity and pack size scaled by the atlas tree"></td>
  </tr>
  <tr>
    <td align="center"><em>A unique's price and its week</em></td>
    <td align="center"><em>The map check</em></td>
  </tr>
</table>

<p align="center">
  <img src="docs/media/map-roller.webp" alt="The map roller pasting its Safe search into the stash, which lights up every map without a deadly mod, then its Ready search, which leaves one map lit" width="100%">
  <br>
  <em>The map roller: Safe lights every map without a deadly mod, Ready only the one that also meets every minimum.</em>
</p>

<p align="center">
  <img src="docs/media/runeshape-tags.webp" alt="PoE2's Runeshape Combinations panel with a price tag beside each reward: 3.9, 15, 4.2 and 1.0 Exalted Orbs, the 15 outlined as the best, and a question mark for an unpriced Uncut Skill Gem" width="100%">
  <br>
  <em>PoE2's Runeshape Combinations: press the price check key (Ctrl+D) with the panel open, and each reward gets its price beside it.</em>
</p>

## How it's different

Price check overlays usually run as a separate window kept on top of the
game, with global hotkeys and background clipboard access. Wayland doesn't
allow that the same way on every compositor, which is why those overlays
need the game on X11 or XWayland.

Waytrade is a Vulkan layer instead, loaded into the game the way MangoHud is:

- **The panel is drawn into the game's own frames,** so it works in
  fullscreen, on any compositor, and leaves the game's direct scanout alone
  while no panel is open.
- **Hotkeys and the clipboard come from the game's own Wayland connection.**
  There's no global shortcut to set up and no portal permission to grant.
- **Your clipboard is kept.** Whatever it held before a price check is put
  back afterwards.
- **It's light:** a small library in the game and a small Rust daemon for
  prices. A headless Chromium starts only for trade searches (the trade site
  requires a real browser) and stops when unused.
- **It's safe:**
  - It doesn't read or change the game's memory or files. It only looks at
    the frames the game shows, the way a screenshot would: around the cursor
    to recognise unidentified uniques, and for item displays.
  - The only keys it presses for you are ones you'd press yourself: the copy
    of the item (Ctrl+C, or Ctrl+Alt+C in PoE2), Left/Right for stash scroll,
    and Ctrl+F, Ctrl+A, Ctrl+V to paste a map roller search.
  - Every web request comes from the separate daemon, never from the game
    client, and follows GGG's rate limits.

The catch: the game has to run on Proton's Wayland driver. Waytrade doesn't
support X11 or XWayland, and has no plans to; other price check overlays
already work there.

## Quick start

You need:

- A Wayland session (KDE Plasma, GNOME, Sway, Hyprland, COSMIC, ...).
- Path of Exile or Path of Exile 2 on Steam, with a Proton that has the
  Wayland driver (`PROTON_ENABLE_WAYLAND`).
- Write access to `/dev/uinput`, which Waytrade uses to send keys to the
  game. Most desktops grant it to the logged-in user. Otherwise, add yourself
  to the `input` group.
- Optional: Chromium or Google Chrome for trade searches, and `xdg-utils` to
  open searches and wiki pages in your browser.

**1. Install.** On Arch Linux and its derivatives, install
[`poe-waytrade`](https://aur.archlinux.org/packages/poe-waytrade) from the
AUR:

```bash
paru -S poe-waytrade
```

On Ubuntu (22.04 or newer) and Debian (12 or newer), download the `.deb`
from the latest [release](https://github.com/Maselkov/poe-waytrade/releases)
and install it:

```bash
sudo apt install ./poe-waytrade_*_amd64.deb
```

On Fedora, download the `.rpm` and install it:

```bash
sudo dnf install ./poe-waytrade-*.x86_64.rpm
```

On openSUSE, install the same `.rpm` with
`sudo zypper install --allow-unsigned-rpm ./poe-waytrade-*.x86_64.rpm`. To
update, install a newer release's package the same way.

On other distros (glibc 2.35 or newer), download the `x86_64.tar.gz`, unpack
it, and run its install script. It installs into `/usr/local`:

```bash
tar -xzf poe-waytrade-*-x86_64.tar.gz
```

```bash
sudo poe-waytrade-*-x86_64/install.sh
```

On SteamOS and other distros where `/usr` is read-only, install into
`~/.local` instead, without `sudo`. The launch option in step 2 is then the
full path the script prints, such as `/home/you/.local/bin/waytrade %command%`:

```bash
poe-waytrade-*-x86_64/install.sh --user
```

To update, run a newer release's script the same way. To uninstall, run the
copy it keeps, with `--uninstall` (and `--user` for a `~/.local` install):

```bash
sudo /usr/local/share/poe-waytrade/install.sh --uninstall
```

**2. Set the game's Steam launch options** (Properties → General):

```
waytrade %command%
```

This turns the overlay on, starts the game on Proton's Wayland driver, and
runs the price daemon for as long as the game does.

**3. Play.** A notice under the login screen says when the overlay is ready.
Hover an item and press **Ctrl+D**. Open the settings with **Ctrl+Alt+S**.

## Hotkeys

| PoE1 | PoE2 | What it does |
|---|---|---|
| **Ctrl+D** | **Ctrl+\`** | Quick look: closes when the mouse moves away. Keep holding Ctrl and move onto it to use it. |
| **Ctrl+Alt+D** | **Ctrl+Alt+\`** | Locked panel: stays open until you click its × or the game. |
| **Ctrl+Alt+S** | **Ctrl+Alt+S** | Settings. Also the gear on a panel. |
| **Alt+D** | | Map roller. Pressed again with it open, repeats the last search. |
| **Ctrl+Alt+F** | | Item displays: starts or stops pricing them. It starts by itself in vaults and Heist. |
| **Ctrl+W** | **Ctrl+Shift+\`** | Opens the hovered item on [poewiki.net](https://www.poewiki.net) ([poe2wiki.net](https://www.poe2wiki.net)). Ctrl+W is also a skill bar slot, so rebind one if you use it. |
| **Ctrl + wheel** | **Ctrl + wheel** | Stash scroll: switches stash tabs with the cursor anywhere. |

The game sees your hotkeys too (the panel is part of its window), so pick
combinations it doesn't use. That's also why PoE2's defaults avoid D, which
moves with WASD. Every hotkey can be rebound in the settings, and the map
roller, item display, wiki and stash scroll keys turned off. Your own Ctrl+C
can open a quick look too (off by default).

The [usage guide](docs/USAGE.md) has the details: what gets priced, the trade
search's filters and estimate, the map check and roller, item displays, PoE2's
differences, settings files and environment variables.

## Troubleshooting

- **No notice when the game starts, or the hotkeys do nothing.** Check that
  the launch options include `waytrade %command%`, and that the game isn't on
  XWayland (`PROTON_ENABLE_WAYLAND=0`): there the panel can draw, but it gets
  no keys or clipboard.
- **The notice says the price daemon isn't answering.** Read its log,
  `~/.local/state/poe-waytrade/daemon.log` (`daemon-poe2.log` for PoE2).
- **The panel says "open /dev/uinput: Permission denied".** Ctrl+D can't
  send the game its copy key. See the `/dev/uinput` requirement under Quick
  start. Until it's fixed, turn on Ctrl+C in the settings and press it on an
  item yourself.
- **Trade searches fail.** Install Chromium or Google Chrome.
- **More detail.** Put `POE_WAYTRADE_LOG=/tmp/poe-waytrade.log` before
  `waytrade` in the launch options for the overlay's log. Add
  `POE_WAYTRADE_DEBUG=1` for a debug window showing focus, the last key and
  the clipboard state.

## Known limitations

- Native Wayland only (see above).
- Only one Vulkan device gets the overlay.
- HDR (PoE2): the overlay's white is as bright as the desktop's SDR white if
  the compositor supports color-management-v1, otherwise 203 nits
  (`POE_WAYTRADE_HDR_NITS` changes it). Translucent edges blend in PQ space,
  so they're slightly off.
- Typing into a panel needs a compositor with layer-shell. On GNOME and
  gamescope, use the mouse wheel and sliders.
- No socket colour filters in trade searches.
- Item displays: tested at 1440p, English game clients only. Rares are priced
  by what's listed, so an unusual enchant or a long list of mods often has no
  listings, and its tag shows "?".
- Runeshape Combinations: tested at 3440×1440 (and on screenshots scaled to
  other sizes), English game clients only.
- With fractional scaling, the game's cursor grows over the panels (Wine
  sizes it for scale 1 there). Setting the cursor to "Desktop" (General tab)
  avoids it.
- The item text still shows up in clipboard managers' history, since they
  see the game's copy.

## Development

How it works, building, testing the UI without the game, and releases are in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## License

poe-waytrade is free software under the GNU General Public License, version
3 or (at your option) any later version; see [LICENSE](LICENSE).

Bundled third-party code keeps its own license:
- `third_party/rmlui` is RmlUi 6.3 core (MIT).
- `third_party/stb` has stb_image (public domain).
- `protocols/wlr-layer-shell-unstable-v1.xml` is wlroots' layer-shell
  protocol, under its own permissive licence (in the file).
- `assets/fonts` has Inter and Cinzel, both under the SIL Open Font License
  (licence files alongside).
- The daemon uses [ocrs](https://github.com/robertknight/ocrs) (MIT or
  Apache-2.0). Its pre-trained models, which the package ships, are under CC
  BY-SA 4.0: Ocrs models (https://github.com/robertknight/ocrs-models),
  trained on the HierText dataset by Google Research
  ([packaging/ocrs-models-NOTICE.md](packaging/ocrs-models-NOTICE.md)).
