# Split-flap build notes (Morgan Manly design, your parts)

## What to print

Use Morgan's files for everything except these 4 replacements.

| Part | Qty | File |
|---|---|---|
| Character Drum | 8 | **Character Drum - 5x3 magnet.stl** (replaces his drum) |
| Enclosure | 8 | **Enclosure - outer sensor.stl** (replaces his enclosure) |
| Sandwich Plate R | 1 | **Sandwich Plate R - sensor.stl** |
| Endplate L | 1 | **Endplate L - ESP32 box.stl** (14 mm deeper) |
| Flaps, gears, gear plate, shim, wire retainer, Sandwich Plate L, Endplate R | as his guide | his originals, unchanged |

- Print the drum far-end face down so the new magnet pocket is open on the bed side. Print the enclosure the way he does.
- The display gets 14 mm longer on the left, about 334 mm overall.

## What changed and why

- **Magnet:** Your 5 × 3 sits in a new ⌀5.2 × 3.1 pocket in the hub at the drum's **far** end, 9 mm from the axis. His 3 × 1 notch at the motor end is no longer used.
- **Hall sensor:** Each drum's far end faces the next module's side wall, 1.1 mm away. So the sensor for drum *k* sits in a pocket on the **outside of module k+1's wall**, 9 mm left of the axis. The sensor for drum 8 sits in Sandwich Plate R.
- **Sensor wires:** A 3.2 × 1.0 mm groove runs down and back from the sensor pocket to the electronics bay. The three legs lie in the groove; solder thin wire on at the bay end. On Sandwich Plate R the legs go straight through the plate into the endplate cavity instead.
- **ESP32:** Lives in the deeper left endplate, along with your barrel jack (⌀8.2 hole, 14 mm clear around it, drill bigger if your jack needs it). The endplate screws become M3 × 18 (M3 × 22 would hit module 1).

## Electronics

### Where the 74HC595s go

There's one chip in each odd module (1, 3, 5, 7), on a small piece of perfboard in the spot where his PCF8575 sat. Each chip drives its own module and the even module to its right. The 5th chip is a spare.

| 595 pin | Connect to |
|---|---|
| 16 VCC, 10 SRCLR | 3.3 V |
| 8 GND, 13 OE | GND |
| 11 SRCLK | CLK line |
| 12 RCLK | LATCH line |
| 14 SER | Chip in module 1: ESP32 GPIO 23. Other chips: DATA coming from the previous chip |
| 9 Q7′ | DATA out to the next chip |
| Q0 (15), Q1 (1), Q2 (2), Q3 (3) | this module's ULN2003 IN1–IN4 |
| Q4 (4), Q5 (5), Q6 (6), Q7 (7) | right-hand neighbour's ULN2003 IN1–IN4 |

Run the 595 on 3.3 V so the ESP32's signals read cleanly. The ULN2003 inputs still switch fine at 3.3 V.

### Wires through each wall hole (his 4-pin hole, x −6…12, y 16…26)

| Between | Wires |
|---|---|
| ESP32 box → module 1 | 5V, GND, DATA, CLK, LATCH, SENSE (6) |
| odd → even module (same chip) | 5V, GND, CLK, LATCH, SENSE, DATA-out, IN1–IN4 for the even module (10) |
| even → next odd module | 5V, GND, CLK, LATCH, SENSE, DATA (6) |

Use thin wire (28–30 AWG). Solder straight through or use pin headers, whatever fits the hole.

### Hall sensors

- All 8 A3144 outputs join onto one SENSE wire to ESP32 GPIO 32. No resistor needed: the firmware turns on the pull-up, and the A3144 outputs are open-collector, so sharing one wire is safe.
- Each A3144: VCC → 5V, GND → GND, OUT → SENSE.
- The branded (text) face points at the drum.
- Magnet polarity: before gluing each magnet, hold it to a powered sensor and find the face that pulls OUT low (the south pole). Glue that face pointing out of the drum.

### ESP32 pins

| GPIO | Use |
|---|---|
| 23 | DATA to the chip in module 1 |
| 22 | CLK |
| 21 | LATCH |
| 32 | SENSE (shared hall line) |
| VIN / GND | 5 V supply |

### Power

- You need a 5 V supply of at least 2 A (3 A is better) into the barrel jack, for example a phone charger with its cable cut and wired to the jack.
- It feeds every ULN2003 +, every A3144 VCC and the ESP32's VIN.
- Put a 470 µF cap across 5 V / GND in the ESP32 box.
- Never use 12 V: these are 5 V motors.

## Hardware (from his list, adjusted)

- M3 × 30 countersunk ×32
- M3 nuts ×40 (42 with 300 mm rods)
- M3 heat-set inserts ×4, 5 mm OD × 5 mm long (the holes are 4.5 mm)
- M3 threaded rod ×4, each about 314 mm (8 × 37.9 + 11), or 300 mm with the right-end enclosure. See [Threaded rods](#threaded-rods).
- M3 × 18 ×2 for Endplate L
- M3 × 8 ×2 for Endplate R (plus 2 for Sandwich Plate R with 300 mm rods)

## Threaded rods

**Standard, about 314 mm.** The rods go right through both sandwich plates, with a nut on each end. From the nut pocket in Plate L to the outer face of Plate R is 306.5 mm, and two nuts bring that to about 311.3 mm. Keep the rod no more than 4 mm past Plate R's outer face, or Endplate R won't close; let any extra stick out on the left, into the ESP32 box. Measure your real stack before cutting.

**300 mm rods.** These are too short for the standard parts (8 enclosures alone are 303 mm). Use `Enclosure - RIGHT END for 300 mm rods.stl` as module 8 and 4 × `Plate L nut spacer.stl`. **Designed from the STLs and sliced, not test-printed yet.**

1. Before the drum goes into module 8, put nuts in the two front hex pockets (from inside) and in both side slots of each back corner.
2. Screw the four rods in from the left, holding each front nut in its pocket with a finger: through the front nuts, and through the deeper of the two back nuts. Each should end about 7 mm short of module 8's open edge.
3. Slide on modules 7 to 1, then Plate L. Fill its hex pockets with the spacers and tighten a nut on each rod outside them, a little at a time, only until snug. The front nuts sit on 0.8 mm of plastic.
4. Screw Plate R to module 8's two back corners with M3 × 8. Its two front holes stay empty, so its front edge is not clamped.
5. Endplate L's top front corner overlaps the nut there by up to about 1 mm. Shave the inside of that corner until the endplate seats.

Rebuild the files with `python3 tools/build_end_enclosure.py stl <output folder>`. The right-end enclosure also accepts 314 mm rods.

## First power-up

1. Arduino IDE: install the ESP32 boards package, plus the UniversalTelegramBot and ArduinoJson libraries. Board: "ESP32 Dev Module".
2. Make a bot with @BotFather and get chat IDs from @userinfobot. Copy `secrets.example.h` to `secrets.h` next to the sketch and fill in the token, chat IDs and WiFi details. `secrets.h` is gitignored.
3. Flash before closing the endplate. To reflash later, take the endplate off (2 screws).
4. On boot, each module homes **one at a time** (about a minute total). Each one turns until its magnet trips the shared line, measures one full turn, and parks.
5. Send `/status`. A "NOT HOMED" module means the magnet is flipped or the sensor is too far away.
6. Calibrate: send 8 spaces, then `/nudge N 10` (or a negative number) until module N shows a clean blank. Offsets are saved.
7. If the drums spin backwards, set `REVERSE = true`. If motors skip, raise `STEP_US`.

## Known risks (none of this has been built or tested yet)

- **Sensor gap:** About 1.3 mm from magnet to sensor face. If a module never trips, glue the magnet slightly proud of the pocket or sand the sensor pocket deeper.
- **Wall hole:** The 10-wire runs between paired modules are the tightest fit. Test-fit wire through one printed enclosure before building all 8.
- **Untested firmware:** The firmware hasn't been compiled here. Expect to fix small compile errors on the first build.
