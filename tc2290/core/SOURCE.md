# Where the TC 2290 core comes from

Written for Reflecticon, 2026-12-10, from TC Electronic's documents for the unit and the firmware's own
code. **This copy is canonical.** The private project the work started in (`~/code/00-tc-2290`, not under
version control) keeps the disassembly, the scans, the transcription notes and a harness
(`emu/unit_test.cpp`) that includes `core/unit.hpp` from here.

| Here | What |
|---|---|
| `core/unit.hpp` | the unit, one 128 kHz sample at a time: the MC68B03 and its bus, the delay memory and its page registers, the VCO, the analog routing (sheets 1-3, 5 and 6 of the schematics) |
| `core/converter.hpp` | the converter daughterboard, from TC's published figures (its schematic is not public; see below) |
| `core/engine.hpp` | the unit as a streaming effect: boot, the driver that types settings on the front-panel keys and reads them back from RAM, preset recall offered to the host, panel keys and adopt, the battery RAM, the rate bridge, the level meter |
| `plugin/` | the kit adapter: parameters, readouts, the factory preset table, the ROM table, the front panel (`tc2290_panel.hpp`) |

The CPU is the shared 6303 core (`../../ensoniq/cpu6303/hd6303.hpp`, `Variant::MC6801`, unchanged), written
after MAME's m6800 / m6801 devices (BSD-3-Clause, Aaron Giles; the licence is
`../../ensoniq/cpu6303/LICENSE-mame-cpu6303`, its provenance `../../ensoniq/SOURCE.md`).

No ROM bytes are here. The plugin knows the 28.12 firmware image (32 KB, a 27256) by its size and
SHA-256 (`8519fd39...a490`) and refuses any other at boot. The 27.04 image is not supported yet: none of
the RAM addresses below were checked in it.

**Checked gate by gate (2026-12-12).** The private project transcribed main-board sheets 1-3 into netlists and
simulated them in Icarus Verilog, one module per chip, running the 28.12 firmware on the drawn bus and
comparing the delay memory's bit stream with this core's. That found three things the core had wrong, now fixed
in `unit.hpp`:
- **F1**: the address counter (IC19) is held clear while PA4 (nNEXTADR) is high, so there is no page end and no
  NMI until the firmware drives PA4 low (0.733 s into boot);
- **F2**: the S&H strobe: CB1 is the stretched strobe itself, so CB2 comes back high after each ORB write and the
  4051 samples once;
- **F3**: the board writes each nibble before it reads one at the same address, so at a 0 ms delay (read page =
  write page) it plays what it has just written. The core read first and played audio about 1 s old.
  `tc2290_check_machine` now tests it (DELAY 0 ms, fully wet).

With the three fixed, the core and the gate sim agree except for one memory page at boot; two more changes (F4, F5)
in the project's notes would cover that, and are not made here.

## The documents

All by TC Electronic, read from scans (no text layer; the schematics at 300-330 ppi):
- **Schematics TC 2290 Dynamic Digital Delay** (44 pages, 1986-87): main board 2901-2 sheets 1-8 and 2A,
  the Danish part lists, the display board, the external effects board 2904-1, the PCB layouts, the front
  panel drawing with its key and LED codes (page 38) and the special-number lists.
- **TC 2290 owner's manual** (115 pages): the controls (chapter 5), the factory presets (9.1), the
  specifications (page 91), the block diagrams (pages 84-85).
- **TC 2290 option manual** (29 pages, "version 27.05 - 30.08 dec.89"): the sampling options and the
  memory expansion.

## What comes from the firmware (28.12)

Found by disassembling the image and running it on the model; each was checked by typing on the model's
keys and reading RAM, latches and display back.
- **The bus.** The address decode of sheet 1: SRAM $4000-5FFF (HM6264, battery backed), the EPROM
  $8000-FFFF, the HCT670 page registers at $0040-43, the MC6821 PIA at $0180-83, the MC6850 ACIA at
  $0140/41. The PIA's port B is a byte bus to the DAC-08, the display and three latches; CA2 strobes the
  latch PA0/PA1 pick (4511 digits, 40174, 374), CB2 low lets the sample-and-hold PA0-2 pick follow the
  DAC. Nothing else decodes: a read elsewhere returns the address's low byte left on the multiplexed bus,
  which the firmware relies on.
- **NMI = bit clock / 512**: one per memory page. The LEARN key's loop (DA62-DB85) times two taps in NMI
  counts and only reads true at 2 kHz, the nominal 1.024 MHz bit clock over 512.
- **The bit clock law**: f = 1.024 MHz x (X1 + (PITCH - 170) / 32) / 170. Below 100 ms the delay is set in
  0.1 ms steps on 0.5 ms pages: for T tenths the firmware takes Q = (T + 2) div 5 pages and
  X1 = $AA - 34 (T - 5Q) / Q (ADC5-ADFB), which holds only if the clock is proportional to X1. Its servo
  (9DDE) splits a correction 32 : 1 between X1 and PITCH. Sheet 3 agrees: IC64-B integrates the CV
  currents and steers a 74LS628, a frequency-locked loop.
- **The VCO's floor** is the 628's own: C309 1 nF with RNG grounded puts the nominal clock at the
  datasheet's FC = 5 V point, and FC = 1 V gives an eighth of it (TI SDLS186, figure 1): 128 kHz.
  This sets the model's render rate.
- **The keys**: the 400 Hz output-compare timer scans one row a tick over 7 phases, so a key is seen
  every 17.5 ms. The driver holds each key 70 ms with 90 ms between: a 50 ms gap lost keys at 4 of 12
  phases, 70 ms at none. Codes are the front panel drawing's (row x 10 + column); LEARN is on P20 only.
- **The settings in RAM** (`core/engine.hpp`): the current preset $5555; delay $4060/61 (bit 15 = tenths);
  feedback, volumes, total and pan $4062-66; the three modulation sets' speeds $4067-6C and depths
  $406D-6F; their waves $558A-8C; HI-CUT $5581, LO-CUT $5582; the selects $5583 (FEEDBACK), $5584
  (OUTPUT), $558D (MODULATION); PAN DELAY-DIRECT $5585; DELAY MOD, PAN MOD, DYN MOD $558E-90; DELAY
  INVERT $5591, FEEDBACK INVERT $5592, DELAY ON $5593, REVERSE $5594.
- **The detectors read backwards**: the firmware complements both readings before use (COMB at $BE01
  for INPENV, at $FBCD for PPHENV), so their voltages fall as the level rises. The PPM's thresholds on
  the complemented reading ($0D $29 $5A $80 $B5) are -20 / -10 / -3 / 0 / +3 dB about $80 within
  0.1 dB: a linear detector.
- **The factory presets 80-99**: each recalled on the model's keys and its settings read from RAM. They
  agree with the owner's manual's table (9.1) in delay, feedback and the modulation columns; the names
  are the manual's. `tests/check_machine.cpp` section 1 checks the plugin's table against the firmware.

## What comes from the schematics' part values

- **VCAs** (dbx 2150A, -6.1 mV/dB, the DAC-08 at 10 V over 256 codes). DIRECT and DELAY: 1K21 from the
  CV buffer, 5K36 to +15 V, 105 R to ground at VC: 0.50 dB per code. The firmware moves the code by one
  per 0.5 dB volume step from 99 down to 20, as the manual says. FEEDBACK and PAN: 2K87 into 105 R:
  0.2255 dB per code.
- **The feedback filters** (sheet 6): LO-CUT is C609 47 nF into R625 100K, with R623 33K (LF0) and R624
  15K (LF1) switched across it: 34 / 136 / 260 / 360 Hz for the manual's off / 0.1 / 0.2 / 0.4 kHz.
  HI-CUT is R626 5K6 and R627 10K in series into C610 3n3, each shorted by a switch: 3.1 / 4.8 / 8.6 kHz
  or no filter for the manual's 2 / 4 / 8 / 33 kHz.
- **The input mute**: a BF245A in series, its gate through C622 22 nF and R642 3M3 (73 ms).
- **The detectors' release**: INPENV C618 0.22 uF into R653 22K (4.8 ms), PPHENV C616 2.2 uF into R656
  33K (73 ms). The attack is fast (a fifth of the gap per 128 kHz sample).
- **The CV smoothing**: the VCA control ports (1K21 || 105 R || 5K36 into 22 uF, 2.1 ms) and the VCO's CV
  network (R317 || R333 into C312; R333 into C306).

## Model choices (assumptions)

- **The converter (`core/converter.hpp`)** is the one part with no schematic: the daughterboard on J5
  (ADSUM in, DAOUT out) is not drawn in the service schematics and no copy was found (searched
  2026-12-10). It is modelled from TC's figures instead: "Dynamic Differential Conv." at a 1 MHz sample
  rate; -3 dB at 25 kHz, -12 dB at 30 kHz; 20-23000 Hz +-0.5 dB; more than 100 dB dynamic range; under
  0.05 % THD. It is a syllabically companded delta modulator: the step grows while the last six bits
  agree (the shortest run that meets the THD figure: three, four and five give 0.09, 0.045 and 0.025 %)
  and decays over 4 ms; the integrator leaks over 1 ms; the largest step passes a full-scale 23 kHz
  sine, the smallest gives a 108 dB range. The decoder rebuilds its step from the bits it reads, as a
  delay line must. The reconstruction filter is a 4th-order Chebyshev (0.5 dB ripple, edge 22.65 kHz)
  on a fixed 512 kHz grid: it does not move with the bit clock. Through the whole chain: -3.0 dB at
  25 kHz, -12.3 dB at 30 kHz, +0.5 / -0.2 dB from 20 Hz to 23 kHz. The real board's circuit, its noise
  and the way it overloads will differ.
- **The converter's gain is -3.0 dB** (with the filter's -0.5 dB, -3.5 dB). With identical networks the
  firmware always runs DELAY 7 codes (3.5 dB) hotter than DIRECT (total, direct and delay at 99 give
  DIRECT $2F, DELAY $28), so it is making up a 3.5 dB loss in the converter path. DIRECT $2F is taken
  as unity.
- **The feedback loop's gain is +0.3 dB at 99 %** at 1 kHz (FBK code $18; `kLoopDb`): the manual says
  full feedback "produces a pitched sound" at short delays, so the loop is at or just over unity there.
- **The pan law.** The firmware's PAN codes for positions 0, 5, 10, 20 ... 90, 95, 99 are taken back to a
  position and the panner is linear in it, with complementary outputs (g, 1 - g). The firmware gives
  whatever is panned 3.5 dB more at the centre than at the ends, which a single linear VCA panner needs.
  The rest of the pan network (R573, R577-R580) is not legible enough on the scan to derive the law.
  Delay 0 = right, 99 = left; direct 0 = left, 99 = right (the manual).
- **Unpanned delay is in antiphase between the outputs**: the owner's manual, 5.5 case 4, "equal
  strength, but phase reversed to both LEFT and RIGHT". Sheet 5's IC81-C/D are the sum and difference
  stages, but which output carries the inversion is not legible: the model inverts the right one.
- **The detector gain**: 180 codes per unit of peak, which puts the red +3 LED just past the converter's
  full scale. The manual gives no level for the bar. INPENV (the DYN section's envelope, the THRESHOLD)
  is assumed to have the same gain.
- **The rails**: the stages before the converter clip softly at +6 dB over its full scale.
- **INPUT GAIN** is a plain gain in front of everything.

## The plugin around it

- **Settings are typed on the unit's own keys** (`core/engine.hpp`): a section at a time (recall, delay,
  feedback, the filters, volumes, pan, the modulation sets, the switches), each verified from RAM and
  retried up to three times. A preset chosen alone is recalled and its settings offered back to the host
  (`FirmwareOffer`), so they are not typed over; panel keys stop the driver, and after 600 ms without one
  what they set is offered for the host to adopt.
- **The battery RAM** (8 KB) is the machine state saved with the session, so stores in presets 0-79
  survive a reload.
- **Tails** (`plugin/tc2290_machine.cpp`, `tail_seconds()`): computed from the design. The loop's gain at
  its peak is the FEEDBACK code's VCA gain (0.2255 dB a code) plus `kLoopDb` and the converter's gain,
  at the reconstruction filter's ripple peaks (0 dB, where 1 kHz sits 0.5 dB lower): +0.8 dB at 99 %.
  With a HI-CUT in the firmware drives the VCA one code hotter, which counts; the filter's own loss is
  above the peak and does not. A repeat falls by the loss per delay, so the ring is delay x (1 + 60 / loss)
  plus 1 s, and endless from FEEDBACK 97 % (where the loss reaches 0 dB; 96 % at 1023 ms rings 162 s).
  Modulation and the DYN section only move the repeats, so they are not counted.
- **Own mix**: the unit's DIRECT and DELAY volumes are its dry and wet (`Info::own_mix`), so the plugin
  has no Mix of its own.

## Not modelled

- MIDI (the ACIA is idle), the TC link, the pedal and remote inputs.
- The external effects loop (the 40174's switches are latched and drawn, but no audio goes out).
- Memory beyond the standard 1 s (1 Mbit, 2048 pages) and the second delay card on J8.
- The sampling options' hardware (the option manual's SA01 / SA02 / FATR / STSA).
- The DIR OUT jack (direct only), and the input stage's own noise.
