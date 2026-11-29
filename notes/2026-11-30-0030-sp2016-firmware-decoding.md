# SP2016: more of the firmware decoded (gate, RMX modes, Multi Tap knobs, readouts)

The decoding itself is in the SP2016 project's note `2026-11-29-2230-gate-rmx-modes-multitap-knobs.md`;
the core here is a copy (`sp2016/core/SOURCE.md`). What changed for the plugin:

- **Gated Reverb:** a working gate (THRESHOLD, GATE ATTACK, GATE RELEASE, 0-99 as on the unit). The
  ROM shows it is run by the host CPU, ramping the two output gains; the plugin follows that loop.
  Two things are assumed because no recording of the unit's gate exists: how often the loop steps
  (a full ramp takes 30 to 335 ms) and the level scale (the factory default threshold cuts a drum
  hit's reverb about 300 ms after the hit). Decay now covers the full 0.2-9.9 s (see the follow-up below). CLEAR / RESUME REVERB softkey added (the program sheet lists it).
  New presets "Gated snare 4 s" (the sheet's defaults) and "Long gate 2.6 s".
- **RMX Simulation +:** NONLIN and NATURAL now work (a bytecode-interpreter bug); new Program knob
  and presets. Decay and pre-delay ranges now the ROM's: 50-750 ms and 0-800 ms (were 0..58 steps
  and about 100 ms).
- **Multi Tap Delay:** Taps (1-25 per channel), Last tap (300-1200 ms), Envelope (six shapes),
  Spacing, Pre-delay 1 and 2 (0-200 ms). Feedback stays at zero.
- **Readouts and ranges:** Gated's pre-delay, factors and rolloffs follow its ROM (as Stereo Room's);
  RMX pre-delay in ms. STATUS lamps: Room, Plate, Hi Density Plate and Gated now light MONO.
- **DEFINE** shows the ROMs' own legends for the new knobs ("0<SLOW---FAST>99", "TAPS PER CHANNEL").

Plugin parameter list changed (new knobs; no release yet, so nothing to keep compatible).

Not done: Multi Tap feedback and last tap under 300 ms.

## Follow-up: Gated decay and Generic Reverb
Two parallel investigations (each on its own copy of the SP2016 project), patches applied one at a
time with the bit-exact check after each:
- Gated Reverb's decay ran away above 4.0 s because a handler segment stopped one statement early,
  leaving one filter coefficient at its ROM value. Fixed: the full 0.2-9.9 s range is stable and
  follows the labels; the real-unit match is unchanged or better (0.88-0.92).
- Generic Reverb is in: an unrun handler (the combs were never fed) and a datapath scaling error
  (XPROD rows 128x too hard; no effect on the other programs). Its ROM is now required (seven in
  all). No recording of it exists, so it is plausible rather than matched.
- Three Stereo Room segments also ended mid-statement; fixed, its match unchanged.
