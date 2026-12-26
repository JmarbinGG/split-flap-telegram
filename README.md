# Split-Flap Telegram Board

An 8-character, 3D-printed split-flap display that shows messages you send it over Telegram.

This is a remix of **[Morgan Manly's Split Flap Display](https://github.com/ManlyMorgan/Split-Flap-Display)** ([MakerWorld](https://makerworld.com/en/models/1116618-split-flap-display-modular-with-web-interface)). His flaps are used unchanged, and so are his mechanics except for a looser center gear. What's different:

| | Original | This remix |
|---|---|---|
| Controller | ESP32-C3 SuperMini | ESP32-WROOM-32 devkit (30-pin) |
| Motor control | PCF8575 I/O expander per module (I2C) | One 74HC595 per pair of modules (shift-register chain) |
| Homing | A3144 per module, own pin | All 8 A3144s on one shared wire |
| Magnet | 3 × 1 mm | 5 × 3 mm |
| Messages | Web interface | Telegram bot |
| Width | 320 mm | ~334 mm (deeper left endplate holds the ESP32) |

> **Status: rev 0, not yet built or tested.** The modified parts and the firmware have not been printed or compiled yet. Build one test module first (see below) before printing all eight.

---

## What's in this repo

```
stl/
  modified/        5 parts changed for this remix (print these instead of the originals)
  original/        Morgan's unchanged parts + all 37 flaps
firmware/
  SplitFlapTelegram/SplitFlapTelegram.ino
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
| `Center Gear - loose bore.stl` | 8 | Bore for the gear plate's peg opened from ⌀4.73 to ⌀5.03 mm (0.2 mm clearance per side, was 0.05), with a 0.4 mm chamfer at the mouth. Already oriented for printing; print it without supports |

### Original parts (unchanged, from Morgan)

Gear plate, motor gear, shim, wire retainer (×8 each), Sandwich Plate L, Endplate R (×1 each), and the flaps (37 per module: blank, A–Z, 0–9).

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
2. Install the libraries **UniversalTelegramBot** (Brian Lough) and **ArduinoJson**.
3. Create a bot with **@BotFather** and copy its token. Get the chat IDs of everyone allowed to send messages from **@userinfobot**.
4. In `firmware/SplitFlapTelegram/`, copy `secrets.example.h` to `secrets.h` and fill in your WiFi name and password, bot token and allowed chat IDs.
5. Flash.

`secrets.h` is in `.gitignore`, so your real WiFi password and bot token stay out of git. Anyone with the token can control the board, so never share it.

### Telegram commands

| Command | Does |
|---|---|
| any text | shows it, 8 characters per page (`<3` or ❤️ = heart, if you add a heart flap) |
| `/home` | re-homes all modules (~1 min) |
| `/nudge N D` | shift module N by D steps (fine calibration) |
| `/cal N S` | set module N's offset to S steps |
| `/status` | offsets, measured steps per turn, errors |

### Calibration

Send 8 spaces, then use `/nudge N 10` or `/nudge N -10` until module N shows a clean blank. Offsets are saved on the ESP32. If the drums spin backwards, set `REVERSE = true`. If motors skip, raise `STEP_US`.

---

## Warnings

- **5 V only.** These are 5 V motors on ULN2003 drivers with no current limiting. 12 V will cook them.
- Use a 5 V supply of at least 2 A. The ESP32's USB port can't power the motors.
- Magnet polarity matters: the A3144 only reacts to the **south** pole facing its branded side.

## Known risks (rev 0)

- The original center gear jammed on the gear plate's peg and snapped in the first test print. The looser one is untested. It must spin freely on the peg; don't force it.
- The ~1.3 mm sensor gap is untested. If a module won't home, seat the magnet slightly proud of its pocket.
- The 10-wire run between paired modules is the tightest fit.
- The firmware hasn't been compiled. Expect small fixes on the first build.
- Morgan's flap set has no heart. To add one, swap a digit flap for a heart design and put `~` in the firmware's `CHARSET`.

---

## Credits and license

- Original design: **Morgan Manly**, [Split Flap Display](https://makerworld.com/en/models/1116618-split-flap-display-modular-with-web-interface), CC BY-NC-SA 4.0.
- This remix (modified parts, firmware, docs) is shared under the same license: **[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)**. Personal and non-commercial use only. Credit the original and share changes under the same terms.
