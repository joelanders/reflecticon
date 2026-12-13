# Where the H910 core comes from

Ported on 2026-12-10 from the private H910 research project (`~/code/00-next-verilog-sim-explore/eventide-h910`),
whose Python model was built from the technical manual's schematics (T15-T22) and alignment pages (T1-T4). The
unit has no PROMs or firmware: it is hard-wired 74C / 74S / 4000 logic with an ECL clock, so the drawings are the
whole design and the machine needs no files. The C++ follows the Python statement for statement, so the two give
the same numbers:

| Here | There | What it is |
|---|---|---|
| `core/hd910.hpp` | `emu/hd910.py` | the HD910 board at time-slot level: 8 slots a sample, the FIN sync and IC46 windows, INCB / DECB, the base, mod-3 and pointer counters, the adder's 3K fold, the B ring, the IC47 crossfade ramp and its REFA resistor DAC, the two latch levels |
| `core/ha920.hpp` | `emu/ha920.py` | the HA920 board: input legs, LEVEL / FEEDBACK / F.B. PHASE networks, Sallen-Key filters, ADC scaling, the DAC law, the MANUAL wiper network and VCO law, the C.V. input, the A.F. servo's parts, the alignment's calibration |
| `core/unit.hpp` | `emu/unit.py` | the whole unit at 4 x fs with the feedback loop: the front panel's lines to the board, the A.F. servo running sample by sample, the HR930 PITCH RATIO readout |

From the H949 machine (moved to `shared/` for both): the s-domain toolkit (`shared/core/sdomain.hpp`) and the
dbx 303C compander card (`shared/chips/dbx303c/`), which stands in for the H910's 303A modules.

Checked after the port (2026-12-10, `h910_check_machine REF_FILE`, the reference written by the project's
`emu/refgen.py`): in nine front-panel settings (DELAY ONLY with and without feedback, MANUAL up, down and at an
octave up, C.V., A-F, KYBD, and one with DELAY ONLY, the buttons, the control and FEEDBACK changed while it runs),
every sampled output within 3e-14 V of the Python model, the sums of squares equal to 10 digits, and the board's
counts (FIN events, INCB, DECB, pointer wraps, ramps, the pointer and CHP at the end) and the readout equal. Both
are built without fused multiply-adds (the kit's `-ffp-contract=off`); with them the two part by up to 2e-6 V.

**Checked gate by gate (2026-12-12).** The project transcribed the HD910 sheets (T15-T18) into netlists and
simulated the drawn board in Icarus Verilog, one module per chip, against the Python model: 156 of 156 cases agree
word for word (RAM writes, LTCH and the REFA code). That found three things the model had wrong, now fixed in both
(the reference changed in its `af` and `changes` cases; the core matches the new one within 2.3e-14 V):
- ZD falling while running steps the base once more (IC49 makes the base clock ZD xor DECA);
- AFST holds IC34 in load for about 7 ms (.1 uF into 100K: 232 sample periods), so a borrow or carry out of
  pointer bits 7:0 is lost meanwhile; deselecting A-F ends the hold;
- a DECB while DLY is high still toggles CHP and trips the ramp (DLY only clears the 74C193s).

Not changed: the drawn converter clips at 1014, the model at 1016 (two counts, set by propagation delays the
sheets don't give).

## What is read off the pages, and what is assumed

**CONFIRMED** (read off the technical manual's pages):
- the clock: an LC-tuned ECL oscillator divided by 4, 16, 3 and 8: 1536 clocks and 8 time slots a sample; the
  alignment tunes it for TRIG = 33.5 kHz, so fs = 33,500 Hz (T4, T8, T15);
- the single-slope ADC and its 10-bit counter, the 4K x 10 RAM with its 12-bit base counter (3K of delay line),
  the 10-bit pointer, the 1K B ring, the AD7530 multiplying DACs crossfaded by REFA / REFB from IC47's count
  through the weighted resistors (T8-T9, T15-T18, the T22 timing diagram);
- the analog path's resistors and capacitors as printed (T17, T20, T21), the MANUAL pot's 1 MEG LIN network and
  the A.F. servo's monostables, averaging and integrator (T21);
- the alignment's targets: LIMIT at +4 dBm with INPUT LEVEL fully clockwise, 16 V p-p at OUT 1 (T3); the MANUAL
  law's 16.5 / 33.5 / 67 kHz at CCW / centre / CW and the C.V. trim's 67 kHz at the top of its range (T4);
- the front panel's controls and what they do, C.V. from 0 to 7.5 V (owner's manual pp 5-8, in the same PDF).

**DERIVED** (from the sheets, then confirmed by running the model): each FIN edge gives one B read, one A read
and one write-back, so output A plays the input at FIN; the B ring is keyed by input sample; the splice is hidden
only with a 512-word ring and the output resting on B (A's jump lands under B, B's under A); DELAY ONLY uses the
same ring for the short steps, so the four ADD'L DELAY buttons add up in n x 256-sample steps (7.64 ms; the
panel's 7.5), to 3839 samples (114.6 ms; the panel's 112.5) with all four in; the 2:1 ceiling on the ratio.

**INFERRED**: the SET DELAY / PITCH CONTROL SELECT switch bank's contacts are illegible on T20. Which board lines
each button sets (`core/unit.hpp board_lines`) is the one mapping under which all 16 DELAY ONLY combinations come
out as n x 256 samples; in the pitch modes the ring is 512 and each of the two right-hand buttons adds 1024
samples (the owner's manual's "30 + 30"). The signal names at the bank fit.

**HYPOTHESIS** (not printed or not legible; each is marked where it is used):
- IC21 pin 5 comes from the 4022's Q1, not the "14" label it is drawn against (as drawn, nothing ever latches);
- DECA is the ADB line (it is on no sheet's off-sheet list); with it ZD = 1 gives zero delay and ZD = 0 3K;
- HB = LTCHB (cut off at the scan's margin), TY = NTY;
- the ADC: the word saturates at 1016 and 0, zero signal at 508 (OFFSET trimmed for symmetrical clipping); the
  hold capacitor 0.0037 uF is the theory's value;
- the 303A modules are the H949's dbx 303C card (the H910 manual draws the 303A only as a box);
- the F.B. LEVEL trim: "oscillation just ceases" read as a peak loop gain of 0.95, with F.B. PHASE as drawn; the
  other position loads the FEEDBACK wiper with 20K instead of 10K, 1.25 x the loop gain, so FEEDBACK fully
  clockwise runs away there (the plugin's "Reversed");
- MANUAL: f = f0 + k V (the 4046's linear range), MIDF at mid-travel, MAXF solved from the three alignment
  frequencies; a 4046 offset of VDD R1 / R2 cannot meet them with the drawn network, so f0 and k are fitted;
- the A.F. servo: the path from IC6c to the VCO is unsure on the scan; CHP closing IC9a gives V_INT and opening it
  the mirror 2 V_A - V_INT. The other sense locked the servo at a ratio of 0.98 with the pointer running round;
  this one holds it round unity with the pointer within 16 places, as the theory describes;
- IC7's VDD 12 V (the zeners' values are not printed); op amps swing 13.5 V on +-15 V (as the H949 model).

**PLACEHOLDER**: the dbx RMS detectors' averaging time, 10 ms (as the H949's).

**Polarity**: the drawn summing amp is B - A (T17), so output A and output B come out in opposite polarity. The
303A modules' own inversions are not known, so neither is the absolute sign. The plugin keeps output B in phase
with its input (the pitch modes, and DELAY ONLY with 7.5 or 15); output A (DELAY ONLY with neither) is inverted.

**Known mismatch**: HF TRIM. The alignment brings 12 kHz level with 1 kHz; with the values as read the input chain
is -4.3 dB at 12 kHz untrimmed and never comes level. The best trim (14K) leaves -3.0 dB, and the model uses it.
C8 (330 pF) and C9 (.0034 uF) are both hard to read; one of them is probably different.

**Not emulated**: OUTPUT B (option 04, the second variable-delay output; the panel shows the blank plate units
without it carry); the HK940 keyboard (KYBD acts as with no keyboard connected: the ratio holds at 1.00); the PLL's
own dynamics in KYBD; the LIM one-shot (LIMIT lights from the ADC's clip count, held 150 ms); the input and output
transformers (option 03) and the 47 uF couplings; the 3.5-code mismatch between the ADC's zero (508) and the DAC's
(511.5); POWER.

## Documents and thanks

- **Eventide**: the H910 Instruction Manual with its Technical Manual section, 46 pages, on ManualsLib
  (https://www.manualslib.com/manual/1667328/Eventide-Harmonizer-H910.html). Eventide's copyright; not copied
  here. Eventide makes its own H910 plug-in; this is not it, and nothing of it was used.
