# Where the DP Pro core comes from

Copied on 2026-12-07 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dppro`,
`src/`; that project is not under version control, so there is no commit to name). The project's research notes
(`notes/`, dated) hold the evidence for each finding named here.

| Here | There | Changes |
|---|---|---|
| `core/unit.hpp`, `core/unit.cpp` | `src/host/unit.hpp`, `src/host/unit.cpp` | none (the project's copies were brought in line with these, see below). The unit: the 68340 host model running the OS, the two ESP2s, the panel; the OS's own routines called at its main loop's safe point (`load_effect`, `load_algorithm`, `load_variation`, `set_param`, `set_tweak`, `set_mod_slot`, `set_mod_knob`, `set_lfo`); `SideCpu`, a second CPU context over a copy of the unit for the page drawer |
| `core/machine.hpp`, `core/sim40.hpp`, `core/panel.hpp`, `core/audio.hpp`, `core/esp_port.hpp`, `core/m68kconf_dppro.h` | the same in `src/host/` | none (as above) |
| `core/esp2/esp2.hpp`, `core/esp2/esp2.cpp` | `src/esp2/` | none. The ES5511 (ESP2) core, a port of the project's Python model (`tools/esp2sim.py`), matched to it bit for bit |
| `core/musashi/` | Musashi (below) | the CPU state per thread (`M68K_TLS`), see `musashi/LICENSE-musashi` |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that sends the host's settings through the OS's routines, panel keys, the RAM with the session, the rate bridge) |
| `core/pages.hpp` | — | new, after the project's `dpnames` / `dpmod` tools: the OS's own page drawer on a `SideCpu`, for the algorithms' entries, names, ranges, value texts and lists, the mixers, the modulation destinations and the Mod and LFO pages' lists. Checked against the project's tables (`build/pages`, themselves checked against the panel): all 888 entries of the 42 algorithms, every variation, the 134 effect names, the lists, both chips' destination lists; two list texts differ by the trailing glyph the panel crawl kept |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel) |

The plugin holds no ROM bytes and no text from them: only the sizes and SHA-256 hashes of the two 1.10 EPROM
images. Every name, list and value text it shows is read from the user's ROM at run time, by the OS's own code.

**Real time.** Before the copy, the unit gained what the kit needs on the audio thread, in both copies:
`set_realtime(true)` stops the panel trace and I/O log (which grow); the OS-call queue, the timed events and the
68340's serial receive FIFO are fixed rings; the call records hold their arguments in place, with plain function
pointers for their steps. The project's regressions were run on the result: the render byte-identical, the
set-parameter stress (1000 calls, no stack error), recall of all 60 checked effects, Set Tweak, the modulation slots
and LFOs (no byte of the 340 differing), and units on three threads at once giving the same samples as one thread.

**The auxiliary display** (2026-12-07): `Machine::mux` keeps the segments the tick routine (`$20F6`) puts on each of
the LED multiplex's five select lines (`$C40001`, after a blanking write of `$1F` and the segments at `$C40000`). The
OS's display writer `$23944` fills select lines 1-4 from a four-character string and clears line 0, which nothing
else in OS 1.10 writes. Seen: "2005" after recalling effect 2005, "P  1" and "P  2" on the Params pages.

**A session** (2026-12-07): the state is the OS's 128 KB of battery RAM, saved under the boot-counter rule (project
notes 2026-12-07-1545 §5). The OS's System Wake Up (System/MIDI parameter 69, at `$2027AB`) defaults to Restart, which
powers up on DepTh oF SpaCe whatever was running; a session therefore boots as Restore (`$2027AB` = 1), which brings
back the effect with its edits, and the saved value is written back once the boot is done, so the user's own
setting is what the System page shows (`engine.hpp`, `kWakeUp`; notes 2026-12-07-2205 §1).

**Timing choices the plugin adds.** The dry path the host is told: 4 frames at the unit's 48 kHz, measured (a dry
impulse peaks 93, 100 and 184 samples late at 44.1, 48 and 96 kHz, the rate bridge included; notes 2026-12-07-2205
§3). The OS takes the first two Value knob detents after power-up only to arm the knob, as on the unit (notes
2026-12-07-2205 §2). The driver's other figures (`engine.hpp`) are scheduling choices, not the unit's:

| figure | value | why |
|---|---|---|
| `kKnobSpacing` | 30 ms between panel knob detents | above the OS's 5 ms debounce and its 20 ms acceleration threshold (notes 2026-12-07-1543), so each detent counts once |
| `kHold` | 50 ms least key hold | a press no shorter than a person's; whether the OS takes shorter ones was not tried |
| `kQuiet` | 0.8 s after the last key | the host's own edits wait while someone works the panel, then the panel's result is offered to the host |
| `kBootSeconds`, `kBootMaxSeconds` | 6.1 s of the OS before audio, then on until its main screen is sent (at most 10 s) | a cold boot's main screen comes at 5.9-6.0 s (notes 2026-12-07-1545 §6). The splash stays up on the OS's LCD message timer ($20040C) for 4.0 s from when it is armed, then the main screen is drawn (§1); a session's boot (Restore) arms it only after loading its effect, so on 83 of the 134 ROM effects its main screen comes later, up to 6.81 s (notes 2026-12-09-1731), and the boot waits for it |
| ESPs held at boot | except while the OS's load task works | 0.9 s of CPU instead of 2.1; the ESPs must run during a load, or 2121 MuLtiBand CoMpresS stays silent (notes 2026-12-07-2245). Before audio starts, the driver runs them throughout |
| `kSnapEvery` | 0.25 s | how stale the RAM a session saves may be |
| `kMaxQueued` | 4 OS calls | a knob drag sends its newest value, not a backlog |

## Third-party work

- **Musashi** by Karl Stenerud (MIT), https://github.com/kstenerud/Musashi at fc7a6fc. Its
  notice: `musashi/LICENSE-musashi`. Its FPU and PMMU files (`m68kfpu.c`, `softfloat/`, `m68kmmu.h`) are left out:
  the 68340 has neither unit, and SoftFloat 2b's terms (an indemnity) do not go with the AGPL.
- **The ESP2 specification**: "ESP2, Ensoniq Signal Processor 2", Parts I-III (1995), by David Andreas, Jon Dattorro
  and J. William Mauchly, as published at https://freeverb3-vst.sourceforge.io/doc/ESP2.pdf (also on Dattorro's
  site). The ESP2 core is written from its Part I, and names it in its header; no other ESP2 emulator was
  found to compare with.
- **The LCD's character set**: the hardware panel draws the display's characters as 5 x 7 dots after the A00
  table in Hitachi's HD44780U datasheet (`shared/core/hd44780.hpp`, drawn by hand as dot art; no character ROM is read;
  the DP/4 and DP/2 draw their LCDs from it too).
- **The MC68340** modules (`sim40.hpp`) are written from the chip's register layout. MAME's 68340 files (BSD-3,
  David Haywood, Joakim Larsson Edstrom) were read as a cross-check of offsets and bit names; no code was copied.
- **The firmware images** the hashes name are the DP Pro 1.10 EPROM dumps published on DBWBP's synth EPROM page
  (https://dbwbp.com/index.php/9-misc/37-synth-eprom-dumps). The plugin ships none of their bytes.
- **The DP/Pro Reference Manual v1.10** (Ensoniq) for the front panel's layout and the controls' names
  (`plugin/dppro_panel.hpp`).

## Output coupling

**(2026-12-18, `core/engine.hpp`, `kCouplingHz`.)** Each output goes through a first-order high-pass at 1 Hz after
the converters (`shared/core/coupling.hpp`), standing in for the coupling of the analog output stage, which is
not otherwise modelled. The effects' fixed-point loops hold a DC at idle (floor-truncated MAC outputs in recursive
filters; ThE BooMer's sub-bass loop more), and without the high-pass it reached the host: in a sweep of the 134
ROM effects (2 s of noise, then idle) 77 kept more than 1 LSB (16-bit) and the most was 18 LSB (FasT ComPressoR).
Where the corner comes from: nowhere specific. No DP Pro schematic is to hand and neither the Reference Manual nor
the OS gives a corner, a filter or an offset limit (the research project's converter notes, 2026-12-07); the
outputs are taken to be AC-coupled, as audio outputs of the time are. 1 Hz is of the order of the family's one
documented output coupling, the DP/4+ board's 0.78 Hz (`dp4/core/analog.h`; a different design, so only the order
carries over), and far enough below the band to leave it alone (-0.01 dB at 20 Hz), while a held DC dies in about
a second.

## Input Level

**(2026-12-19, `core/engine.hpp`, `set_input_gain`; `plugin/dppro_machine.cpp`.)** The front panel's Input Level knob
(one knob for both channels) is a plain gain on both inputs before the converters, which clip at full scale. With it
straight up, where the Reference Manual advises leaving it ("best signal-to-noise performance"), the gain is unity and
the host's 0 dBFS meets the converters' full scale, as before the knob was modelled. No DP Pro schematic is to hand,
so the knob's real range and law are not known: the plugin's runs -20 to +20 dB, 0 dB at the middle of its travel.
The plugin adds an Output Level after the converters (the unit has none) and a make-up switch that raises the output
by as much as Input Level lowers the input. Both glide to a new setting over about 10 ms.

Why it matters: the effects' arithmetic saturates (the ESP2's adds, shifts and MAC outputs), and a hot input clips
inside the effects before the converters do. In a sweep of the 134 ROM effects with a drum-like test signal, 130 ran
clean at -12 dBFS peaks and 34 at 0 dBFS; the parallel routings add up to 6 dB of their own. The manual's advice,
peaks just under the red Headroom LEDs with the knob straight up, is the same: the Headroom meter's Analog Input
reading is past the knob.

## Not modelled

The analog stages (input and output, the -10/+4 switch; but see Output coupling and Input Level), the digital I/O
option, MIDI (in, out, program changes, controllers), the foot switches, the converters' own delay. The Headroom meter
is the plugin's own (`dppro_machine.cpp`), metering what the converters get (past Input Level) and send (before
Output Level).
