# Split-Flap Telegram Board

An 8-character, 3D-printed split-flap display that shows messages you send it over Telegram.

This is a remix of **[Morgan Manly's Split Flap Display](https://github.com/ManlyMorgan/Split-Flap-Display)** ([MakerWorld](https://makerworld.com/en/models/1116618-split-flap-display-modular-with-web-interface)). His mechanics and flaps are used unchanged. What's different:

| | Original | This remix |
|---|---|---|
| Controller | ESP32-C3 SuperMini | ESP32-WROOM-32 devkit (30-pin) |
| Motor control | PCF8575 I/O expander per module (I2C) | One 74HC595 per pair of modules (shift-register chain) |
| Homing | A3144 per module, own pin | All 8 A3144s on one shared wire |
| Magnet | 3 × 1 mm | 5 × 3 mm |
| Messages | Web interface | Telegram bot |
| Width | 320 mm | ~334 mm (deeper left endplate holds the ESP32) |

> **Status: rev 0, not yet built or tested.** The firmware compiles but has not run on a full board, and the emoji flaps have not been printed. Build one test module first (see below) before printing all eight.

---

## What's in this repo

```
stl/
  modified/        4 parts changed for this remix (print these instead of the originals)
  original/        Morgan's unchanged parts + all 37 flaps
  emoji-flaps/     optional: 11 flaps that swap 0-9 for ten emojis
firmware/
  SplitFlapTelegram/SplitFlapTelegram.ino
  SplitFlapTelegram/flaptext.h          flap order, emoji handling
  SplitFlapTelegram/secrets.example.h   template: copy to secrets.h (gitignored)
docs/
  BUILD_NOTES.md   full wiring, pin tables, first power-up
  PARTS.md         bill of materials with links
```

### Modified parts

| File | Qty | Change |
|---|---|---|
| `Character Drum - 5x3 magnet.stl` | 8 | ⌀5.2 × 3.1 mm magnet pocket in the far-end hub, 9 mm from the axis |
| `Enclosure - outer sensor.stl` | 8 | A3144 pocket + 3.2 × 1 mm wire groove on the outside of the side wall |
| `Sandwich Plate R - sensor.stl` | 1 | Sensor pocket for module 8 |
| `Endplate L - ESP32 box.stl` | 1 | 14 mm deeper; holds the ESP32 devkit and a barrel jack (⌀8.2 hole) |

### Original parts (unchanged, from Morgan)

Center gear, gear plate, motor gear, shim, wire retainer (×8 each), Sandwich Plate L, Endplate R (×1 each), and the flaps (37 per module: blank, A–Z, 0–9).

### Emoji flaps (optional)

A board can have ten emojis in place of 0-9, in this order after Z: ❤️ 🥰 🐵 😘 😼 👀 😊 😋 😢 🫰

![The ten emoji flaps](stl/emoji-flaps/preview.png)

- Print `stl/emoji-flaps/Emoji board flaps - P1S 2-color.3mf` (P1S, 0.4 mm nozzle, black + ash grey). Plate 1 is 5 test flaps, plate 2 the other 21 letters, plate 3 the 11 emoji flaps. All three plates make one module's 37 flaps, so a full board needs 8 of each.
- The 11 emoji flaps replace Z/0 through 9/Blank. The flap body is Morgan's; only the inlays are new.
- On the settings page, set **Last 10 flaps on this board** to **Set 1**. A board with number flaps stays on **Numbers 0-9**. Both run the same firmware.
- **Set 2** in the same list is for a second board: ❤️ 💔 😭 😢 😋 🤔 🐰 👀 😴 and one custom flap, in that order. Send 🧑, 👦 or 👨 to show the custom flap. Its print files are not in this repo.
- An emoji board has no digits, so numbers are spelled out: `7` shows as `SEVEN`, `2026` as `TWO ZERO TWO SIX`.

---

## How it works

**Mechanics:** each module is a drum of 37 flaps turned by a 28BYJ-48 stepper through Morgan's gear set. Every drum has a magnet in its far-end hub. The hall sensor that reads it sits in a pocket on the outside of the **next** module's side wall, about 1.3 mm away. Drum 8's sensor sits in Sandwich Plate R.

**Electronics:** the ESP32 drives a chain of four 74HC595s with three pins (data, clock, latch). Each 595 lives in an odd module (1, 3, 5, 7) and drives its own ULN2003 plus its right-hand neighbour's. All eight A3144 outputs are open-collector, so they share one sense wire to the ESP32.

**Firmware:** at power-up the modules home **one at a time**, so the shared sense line can only be changing because of the module that's moving. Each module's real steps-per-turn is measured on the way. After that, positions are counted in steps. Whenever the line drops and exactly one moving module is expected at its magnet, that module re-syncs. Messages arrive from a Telegram bot. Text longer than 8 characters pages through 8 at a time.

---

## Build order

1. **Buy parts:** [docs/PARTS.md](docs/PARTS.md). Electronics are about $25–35 from AliExpress; hardware is about $15–22.
2. **Test module first:** 1× modified enclosure, 1× modified drum, one gear set and wire retainer, 1× Sandwich Plate R (stands in as the "next wall" for the sensor), plus 37 flaps. Check that:
   - the drum spins freely by hand,
   - flaps drop one at a time,
   - the A3144 output goes LOW when the magnet passes (multimeter),
   - 10 thin wires fit through the wall hole.
3. **Print the rest.** PLA as Morgan designed it. About 700–800 g total. Flaps print best with a 0.2 mm nozzle at 0.1 mm layers; AMS waste is small if every plate is full.
4. **Wire it:** [docs/BUILD_NOTES.md](docs/BUILD_NOTES.md).
5. **Flash** before closing the left endplate.
6. **Assemble** on four M3 threaded rods, each about 308 mm (300 mm pre-cut also works; 310 mm or longer won't fit).
7. **Calibrate** each module from Telegram.

---

## Firmware setup

1. Arduino IDE → install the **ESP32** boards package. Board: **ESP32 Dev Module**.
2. Install the libraries **UniversalTelegramBot** (Brian Lough), **ArduinoJson** (6.21.x, not 7.x) and **WiFiManager** (tzapu).
3. Create a bot with **@BotFather** and copy its token. Get the chat IDs of everyone allowed to send messages from **@userinfobot**.
4. In `firmware/SplitFlapTelegram/`, copy `secrets.example.h` to `secrets.h` and fill in your bot token, allowed chat IDs and a password for the setup WiFi.
5. Flash.
6. Join the **SplitFlap-Setup** WiFi from your phone and pick your home network. After that the settings page is at `http://splitflap.local`.

`secrets.h` is in `.gitignore`, so your real passwords and bot token stay out of git. Anyone with the token can control the board, so never share it.

### Telegram commands

| Command | Does |
|---|---|
| any text | shows it, 8 characters per page (emojis and `<3` work on an emoji board) |
| `/home` | re-homes all modules (~1 min) |
| `/nudge N D` | shift module N by D steps (fine calibration) |
| `/cal N S` | set module N's offset to S steps |
| `/status` | offsets, measured steps per turn, errors |
| `/settings` | link to the settings page |
| `/wifireset` | forget the WiFi and reopen setup |

### Calibration

Send 8 spaces, then use `/nudge N 10` or `/nudge N -10` until module N shows a clean blank. Offsets are saved on the ESP32. If the drums spin backwards, set `REVERSE = true`. If motors skip, pick a slower flip speed on the settings page.

---

## Warnings

- **5 V only.** These are 5 V motors on ULN2003 drivers with no current limiting. 12 V will cook them.
- Use a 5 V supply of at least 2 A. The ESP32's USB port can't power the motors.
- Magnet polarity matters: the A3144 only reacts to the **south** pole facing its branded side.

## Known risks (rev 0)

- The ~1.3 mm sensor gap is untested. If a module won't home, seat the magnet slightly proud of its pocket.
- The 10-wire run between paired modules is the tightest fit.
- The firmware compiles (ESP32 core 3.3.13) but hasn't run on a full board.
- The emoji flaps slice cleanly but haven't been printed.

---

## Credits and license

- Original design: **Morgan Manly**, [Split Flap Display](https://makerworld.com/en/models/1116618-split-flap-display-modular-with-web-interface), CC BY-NC-SA 4.0.
- This remix (modified parts, firmware, docs) is shared under the same license: **[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)**. Personal and non-commercial use only. Credit the original and share changes under the same terms.
