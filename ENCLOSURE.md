# ELRS Pocket Flasher: enclosure spec

A handheld two-part case, a **front shell** and a **back shell**, for:

- an ESP32-S3 3.5" touch display board (LCDwiki ES3C35P, the same board as Elecrow DLE06235B);
- a 1-cell LiPo, 68 × 36 × 10.5 mm.

The device is used in portrait, held in one hand. The only things the user touches are the screen, the
BOOT button (power on), a USB-C cable (charging) and the microSD card.

Source for every board dimension: the manufacturer's outline drawing, `docs/ES3C35P_outline.pdf` (a local copy, not in the repo; download it from the link below)
(QDtech "LCM OUTLINE" V1.0, 2025-07-24; online at
https://www.lcdwiki.com/res/ES3C35P/3.5inch_ESP32-S3_touch_Size.pdf). Values marked **(est.)** are
not dimensioned on the drawing; they are estimates and must be checked with calipers on the real
board before the model is final.

---

## 1. Coordinate system

All board coordinates below use one frame:

- **View:** the board seen from the **front** (display side), portrait, with the USB-C at the **bottom**.
- **X:** mm from the board's **left** edge, increasing to the right (0 to 54.50).
- **Y:** mm from the board's **top** edge, increasing downward (0 to 101.50). The top end carries the
  Wi-Fi antenna.
- **Z:** mm from the **front face of the touch glass**, increasing toward the back.

The drawing's back view is mirrored: X(front) = 54.50 − X(back view).

---

## 2. Board

### 2.1 Outline and stack

| Item | Value |
|---|---|
| PCB outline | **54.50 × 101.50**, corner radius **R3.50** (×4) |
| Total module thickness | **10.50** |
| Z stack, front to back | touch glass 1.00 (Z 0–1.00), LCD 2.20 (Z 1.00–3.20), adhesive 1.00 (Z 3.20–4.20), **PCB 1.60 (Z 4.20–5.80)**, back-side components up to **4.70** (Z 5.80–10.50) |
| PCB front face | Z 4.20, exposed only in the strips above and below the glass |
| PCB back face | Z 5.80 |

All components are on the back of the PCB. The front of the PCB is bare outside the glass.

### 2.2 Display

| Item | X | Y | Size |
|---|---|---|---|
| Glass and backlight outline | 0 – 54.50 | **9.25 – 92.25** | 54.50 × 83.00, the **full board width** |
| Visible area (VA) | 2.27 – 52.23 | 10.90 – 85.34 | 49.96 × 74.44 |
| Active area (AA, pixels) | 2.77 – 51.73 | 11.40 – 84.84 | 48.96 × 73.44 |

Touch is active over the whole glass. The display is offset toward the top: the glass extends
6.9 mm below the visible area but only 1.65 mm above it.

### 2.3 Mounting holes

| Hole | X | Y |
|---|---|---|
| Top left | 3.30 | 3.50 |
| Top right | 51.20 | 3.50 |
| Bottom left | 3.30 | 98.00 |
| Bottom right | 51.20 | 98.00 |

- Holes are **Ø3.20** through, each with a **Ø5.60** copper ring: the keep-out for boss and standoff faces.
- Spacing is 47.90 × 94.50.
- The holes sit in the bare PCB strips above (Y 0–9.25) and below (Y 92.25–101.50) the glass. Bosses
  can therefore reach the PCB from the front as well as from the back.

### 2.4 Parts the enclosure must accommodate

| Part | Where (front frame) | Position | Enclosure feature |
|---|---|---|---|
| **USB-C** receptacle | Bottom edge, back side, flush with the edge | X 27.25 (centered); Z ≈ 5.8–9.3 (est.: about 3.5 tall above the PCB back) | **Required** opening in the bottom wall: 12.5 × 7.0 mm, centered on the receptacle, so common cable overmolds fit |
| **BOOT** button (power on / wake) | Back of the PCB, bottom strip | **X 13.55, Y 98.24** | **Required** plunger through the back shell (§4.4). The user's power button; label it ⏻ |
| **RESET** button | Back of the PCB, bottom strip | **X 40.98, Y 98.24** | **Required**, but recessed: a pin hole of about Ø2.0 so it can't be pressed by accident |
| **microSD** (push-push, card enters from the right edge) | Right edge, back side | Card centerline **Y 31.22**; card plane Z ≈ 6.0–7.6 (est.) | **Required** slot in the right wall: 13.0 (along Y) × 2.6 (Z), with a fingernail notch so the card can be pushed in to release it. The holder starts about 2.5 mm in from the edge (est.) |
| **BAT** connector, 1.25 mm 2-pin, side entry | Left edge, back side | **Y 59.89** | Inside only. The plug enters from the left and the leads bend back to the battery: allow **7 mm clear beyond the left PCB edge** from Y 50 to 70 |
| RGB status LED (5050) | Back side, near the left edge | X ≈ 4.9, Y ≈ 47.8 (est. ±1) | **Optional** Ø3 light pipe to the back face (blue = working, red = failed, green = on a receiver) |
| Wi-Fi PCB antenna | Back side, top end, centered | About X 15–40, Y 1–12 | **Keep clear:** no battery, metal, screws or thick walls behind it; see §3 |
| MEMS mic port | Front, top strip | X 44.68, Y 3.94 | Not used. No hole needed |
| Speaker connector | Right edge | Y 74.39 | Not used. No opening |
| Expansion, I²C and UART headers | Left edge | Y 17.76, 37.46, 83.77 | Not used. No openings |

There is **no power switch** on the board. The firmware powers off from the menu or after 30 minutes
idle, and BOOT starts it again.

---

## 3. Battery

| Item | Value |
|---|---|
| Cell | 1S LiPo, **68.0 × 36.0 × 10.5 mm**, with built-in protection PCM (the board has none) |
| Connector | 1.25 mm pitch 2-pin to BAT (left edge, Y 59.89). Polarity on the silkscreen: **+ toward the top (antenna) end**. Check the lead polarity with a meter first; 1.25 mm battery leads are not standardized |
| Position | Directly **behind the board**, the long side along Y, centered in X: **X 9.25–45.25, Y 26–94** |
| Z | Pocket from Z 11.0 (0.5 mm above the tallest back component) to Z 22.5: 10.5 cell plus 1.0 for swelling and foam |
| Fixing | Ribbed pocket in the back shell plus a 1 mm foam pad; never glued to the PCB |

This position:

- keeps the cell more than 14 mm away from the antenna (Y < 12), so Wi-Fi range isn't affected;
- leaves the BOOT and RESET plunger columns (Y ≈ 96–100.5) clear;
- leaves about 9 mm either side for the battery leads to reach the left edge.

The charger IC runs up to about **62 °C** while charging (manufacturer data). Therefore:

- use **PETG or ASA**, not PLA, which softens near 55–60 °C;
- add a few vent slots in the back shell, away from the battery pocket, e.g. near the top end.

---

## 4. Enclosure design

### 4.1 Overall size (target)

| | Calculation | Result |
|---|---|---|
| Length (Y) | 101.5 board + 2 × 0.4 clearance + 2 × 2.0 walls | **≈ 106.5 mm** |
| Width (X) | 54.5 board + 7.0 left (BAT plug) + 0.4 right + 2 × 2.0 walls | **≈ 66 mm** |
| Thickness (Z) | 1.2 front lip + 22.5 to the battery back + 2.0 back wall | **≈ 26 mm** |

The 7 mm left clearance is only needed from Y 50 to 70, for the battery plug. A narrower case
(≈ 59 mm) can use a local bulge or pocket there instead of a uniformly wide left side.

### 4.2 Front shell

- **Window:** the visible area, X 2.27–52.23, Y 10.90–85.34 (49.96 × 74.44), with a 45° chamfer on the
  outer edge so a finger reaches the screen edges. The on-screen UI has buttons along the top and
  bottom of that area.
- **Lip:** 1.2 mm thick over the glass. It overlaps the glass by 2.0 mm on the left and right, 1.6 mm at
  the top and 6.9 mm at the bottom.
- **Glass contact:** leave a **0.2 mm gap**, or a 0.3 mm foam gasket, between the lip and the glass.
  The glass must not carry the clamping force, and pressure on it can cause false touches.
- **Bosses:** four, on the hole centers (§2.3).
  - OD ≤ 5.5 (inside the Ø5.60 ring), reaching the PCB front face at Z 4.20.
  - Each holds a heat-set insert for **M2.5**.
  - They seat in the bare strips above and below the glass, so they don't touch the glass, which
    ends at Y 9.25 and 92.25.

### 4.3 Back shell

- **Standoffs:** four, on the same hole centers. They press on the PCB back face (Z 5.80) inside the
  Ø5.6 ring and clamp the board against the front bosses.
- **Screws:** four **M2.5** screws from the back face, through the standoffs and the PCB holes, into the
  front-shell inserts. One screw set holds the whole stack. Counterbore the screw heads.
- **Clearance:** keep the inside surface ≥ 0.5 mm clear of the back components (Z ≥ 11.0) everywhere
  outside the standoffs and battery ribs.
- **Battery pocket:** as in §3.
- **USB-C opening and SD slot:** the walls are split between the shells at a parting line. Put the parting
  line so the USB-C opening and the SD slot are each wholly in one part, or cleanly split in two, with
  no thin slivers. Z ≈ 5.8 is a convenient parting plane: the PCB back face.

### 4.4 BOOT and RESET actuators

- The switches are top-actuated SMD tact switches on the PCB back (Z 5.80). They press along +Z,
  toward the back face.
- **BOOT:** a guided plunger, Ø4 cap at the back surface, running from the switch top to the back
  face (about 15–17 mm).
  - Use a printed flexure (cantilever tab) or a separate pin in a guide bore with 0.2 mm clearance.
  - Travel to the switch: 0.3–0.5 mm.
  - Cap flush with the surface or slightly raised, and labeled.
- **RESET:** the same plunger, but recessed 1.5 mm below the surface behind a Ø2 hole, so it is pressed
  with a pin or paperclip.
- **Switch height is not on the drawing (est. 1.5–2.5 mm above the PCB).** Measure it and set each
  plunger so it rests 0.2 mm off the switch at rest.

### 4.5 Optional: battery disconnect switch

The firmware's "power off" is deep sleep, which still draws a small current. For long storage, add an
SS12-type slide switch in the battery's + lead, with a cut-out in the left wall near Y 55–65. While
it is off, USB cannot charge the cell.

---

## 5. Measure on the real board before finalizing

1. Height of BOOT/RESET switch tops above the PCB back face.
2. USB-C receptacle body: Z range and exact width/height (opening is sized generously).
3. microSD holder: Z of the card slot, and how far the inserted card sits from the right edge.
4. Height of the tallest back component near each standoff (the Ø5.6 ring should be clear, check).
5. Battery lead length and exit side on the actual cell, to route it to BAT (left edge, Y 59.89).
6. RGB LED position, if the light pipe is used.

---

## 6. Parts list

| Qty | Part |
|---|---|
| 1 | Front shell, PETG or ASA |
| 1 | Back shell, PETG or ASA |
| 4 | M2.5 heat-set inserts (short, e.g. M2.5 × 4 × Ø3.5) |
| 4 | M2.5 screws, length to suit (about 20 mm from the counterbore to the insert; confirm from the model) |
| 1 | 1 mm foam pad, 68 × 36 |
| 1 | 0.3 mm foam gasket strip for the glass lip (optional) |
| 1 | SS12 slide switch (optional, §4.5) |
| 1 | Ø3 light pipe (optional) |
