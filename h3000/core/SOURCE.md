# Where the H3000 core comes from

Copied on 2026-12-18 from the private H3000 research project (`~/code/00-next-verilog-sim-explore/eventide-h3000`,
not a git repository):

| Here | There | Changes |
|---|---|---|
| `core/board.hpp`, `board.cpp` | `emu/` | none (the board: 68A09 host, memory map, page latch, NVRAM, LCD, keys and knob, 6850 MIDI, MDACs, analog path) |
| `core/dsp.hpp`, `dsp.cpp` | `emu/` | the TMS32010 include points at `shared/chips/tms32010/` |
| `core/cpu6809.h`, `cpu6809.cpp` | `emu/` | none (our 6809 interpreter, see below) |
| `shared/chips/tms32010/*` | `emu/tms32010.*` | the DVP-1's copy, already in this repository; the research project's was the same apart from a header comment |
| `core/engine.hpp` | — | new: the kit's rate bridge, the closed-loop panel driver that types programs, the snapshot |
| `core/programs.hpp` | — | new: the program list read from the effect ROMs' record chains (the research project's `tools/sweep/sweep.py`, in C++) |
| `core/host_side.hpp` | — | new: a copy of the host 6809 and its RAM, run on the message thread to read a program's menus and values |
| `core/menus.hpp` | — | new: walks a program's parameter menus on that copy (soft keys, submenus, each parameter's name, range, units and readout) |
| `core/settings.hpp` | — | new: the running program's parameters as the plugin's 80 slots: which menu they sit on, their readouts and the values typed for them |

The research project stays the master copy: re-copy the files above if it changes. Before copying it was made fit
for the audio thread: the ROMs, battery RAM and boot PROMs come in as bytes (no files), MIDI in and out are fixed
rings, the analog model is built in `power_on()`, and the debug traces are flags instead of environment variables.

## Code

All of it is ours. The 6809 and TMS32010 interpreters were written from the makers' data books (Motorola's MC6809
data sheet and *6809 Programming Manual*; TI's *TMS32010 User's Guide*, 1985, and *First-Generation TMS320 User's
Guide*, 1987, from bitsavers.org). Nothing is derived from MAME.

The PELs' boot PROMs (32 words each, S288 pairs U113/U114, U123/U124, U133/U134) are an optional ROM role in the
research project; this machine uses the built-in loader in `dsp.cpp` instead. That loader is 24 TMS32010 words
decoded from the PROM dumps (the research project's `tools/bootprom.py`), so it is the PROMs' contents as code:
word for word the same as the dumps for all three PELs, which differ only in the PEL number at word 4. [OPEN: the
repository ships no ROM contents; whether this short loader may stay, or the six PROM dumps become a ROM role.]

## The parameters

The OS has no table of a program's parameters: each algorithm's code builds its menus as the soft keys are pressed,
through one OS routine that takes an inline descriptor (the research project's note
`notes/2026-12-19-1519-parameters.md` gives the routine, the edit block it fills, the keypad and soft-key entry
points, and every algorithm's parameters as the walker finds them). So the plugin learns them as a user would: it
presses each soft key on a copy of the unit and reads the screen and the edit block. Names and readouts are the
unit's own LCD text; the names are shortened from it (the part before ':', '=' or '<'). Values are set by typing them
on the keypad and ENT, as the owner's manual describes for any parameter, and read back from the program's record in
battery RAM and its working RAM. That decoding is our own, from the ROM code and the owner's manual; no outside
parameter list was used.

## The ROMs and the documents

- **The ROM set**: H3000-SE 2.16 (SEROM1 OS, SEROM2, SEROM3, the S-V 2.16 studio and presets ROM), from the
  DBWBP archive, contributed by Flavio. The PEL boot PROMs and the PAL fuse maps checked against the code come from
  the same archive's H3500 DFX set (read with a PG4UW programmer, December 2021).
- **Eventide's H3000 service manual** (first printing October 1989; schematic 132072 rev M, PCB 102034 rev F), the
  SynthXL scan: the architecture, the memory map and page latch, the bus timing, the PEL boot, the key matrix, the
  converters and the analog path.
- **Eventide's H3000 owner's manual** (SynthXL scan): the front panel drawing the editor's layout is measured from
  (p. 2), loading programs (p. 8), the program list, MIDI.

## What the emulation assumes

The research project's notes give each assumption with its evidence. The ones that matter here:

- The wire-OR of the ACIA's IRQ with the PEL IRQ (not traced on the schematic).
- The analog path's levels: the converters' full scale is the plugin's +-1.0.
- The DRAM write timing comes from a gate-level simulation of the bus PAL and the counters, not from a measured unit.
- The input bargraphs' driver is not traced: the panel leaves them dark.
- The LCD's glyphs above 0x7F (a few the OS uses: degree, arrows, block) are not drawn yet.
