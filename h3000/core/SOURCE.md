# Where the H3000 core comes from

Copied on 2026-12-18 from the private H3000 research project (`~/code/00-next-verilog-sim-explore/eventide-h3000`,
not a git repository):

| Here | There | Changes |
|---|---|---|
| `core/board.hpp`, `board.cpp` | `emu/` | none (the board: 68A09 host, memory map, page latch, NVRAM, LCD, keys and knob, 6850 MIDI, MDACs, analog path) |
| `core/dsp.hpp`, `dsp.cpp` | `emu/` | the TMS32010 include points at `shared/chips/tms32010/` |
| `core/cpu6809.h`, `cpu6809.cpp` | `emu/` | none (our 6809 interpreter, see below) |
| `shared/chips/tms32010/*` | `emu/tms32010.*` | the DVP-1's copy, already in this repository; the research project's was the same apart from a header comment |
| `core/engine.hpp` | — | new: the kit's rate bridge, the closed-loop driver that loads programs (through the OS's load routine) and types parameters, the snapshot |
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

The PELs' boot PROMs (32 words each, S288 pairs U113/U114, U123/U124, U133/U134) are not in this repository, as
words or as code. `dsp.cpp` (`loader_step`) models what the loader does instead: after RS it takes the brain address
from the host; if the address's page bits name this PEL it reads the brain data and table-writes it to program RAM,
otherwise it reads and drops the data; then it waits while the host holds BIOZ ENABLE and jumps to 0x800. Each of
those steps takes the cycles and bus accesses the TMS32010 instructions would, so the bus, the brain latches and
program RAM see the same thing at the same time. Checked against the real dumps (the research project's, from the
H3500 DFX set; `tools/loader_model/loadereq.cpp`): executing the model with the dumps' words available for data
reads gives program RAM, battery RAM and every output sample identical to running the PROMs, after boot and over ten
program loads.

One algorithm reads the PROMs as data: DIATONIC SHIFT's pitch tracker on PEL3 (100, and the presets on it: 202, 625,
626) runs its peak pick with its table pointer at 0 now and then, a few TBLR reads of words 0-5 per pass (counted
over all 325 programs, `tools/loader_model/sweep.cpp`; no other program reads below 0x800). Without the words those
reads return 0xFFFF (`kNoPromWord`), which ends that scan at its first word, as the PROMs' first word (negative)
does. The output then is not sample for sample the PROM run's: the shifted voices land on the same notes (a 440 Hz
input on 100 and 625: 523 and 660 Hz both ways) with their splices at other times. `DspSection::set_boot_proms`
still takes the dumps, for the research project's comparisons.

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

The research project's notes give each assumption with its evidence; the code tags each `[GUESS]` (about 25). The
ones that change the sound:

- **The feedback path's level** (`board.hpp`, `kFbScale` / `kFbSign`): the gain round the analog feedback loop rests
  on the input Murata's insertion loss, taken as 0.5 (6 dB, a doubly terminated LC ladder's), which makes the
  feedback 1.04 of the input at U6A (the level budget allows 0.52 to 2.3), and on that filter not inverting. 0.5 is
  what the service manual's alignment test leaves with the output module's loss the level budget gives (about
  0.23). Was 0 dB loss (0.52) until 2026-12-21. Every program with analog feedback rings on this figure. The OS writes a program's
  "fdback" percentage straight into the feedback MDAC (50 % = 7Eh, 100 % = FEh), so at 1.04 a repeat through a
  unity program comes back at about the percentage (50 % halves it, 100 % holds it); at 0.52 "100 %" lost 6 dB a
  repeat. With it the feedback programs ring longer: at 2.5-3 s after a burst 245 and 657 SCARY MOVIE, 642
  CRYSTAL ECHOES and the H949s 226/613 are 20-45 dB louder than before. Not yet heard against a unit.
- **The Murata 9th-order low-pass filters** (U5, U28 "AFL811WF", `board.cpp`): no datasheet found; modelled as a
  9th-order filter from the parts' class, not measured.
- **The converters' full scale** (`board.hpp`): U4B swings 9 V p-p at converter full scale (the analog-path note's
  level budget), which is the plugin's +-1.0; the dry and processed references at the same level.
- **BIO's polarity** (`dsp.cpp`, `bio_at`): BIO is taken from the latch's inverted output; with the other output the
  loader could not wait for the host. Decided by what works, not traced.
- **An erased battery RAM** (`board.cpp`): blank RAM reads 0xFF. A new instance starts from it and answers the OS's
  reset question; what the OS leaves in DIATONIC's scale tables after that reset is what 100 and 101 read (see
  shared/README, "Not yet").
- **Bus timing**: where in a PEL cycle IN and OUT drive the global bus, the host slot, the refresh window and the
  DRAM write timing (`dsp.cpp`, from the schematic and a gate-level simulation of the bus PAL and counters, not from a
  measured unit).
- **The wire-OR of the ACIA's IRQ with the PEL IRQ** (`board.cpp`; not traced on the schematic): MIDI in.

The input bargraphs follow two LM3915s in bar mode on the pre-emphasised input after the input MDAC (the research
project's note 2026-12-19-1508, bargraphs and glyphs): from the schematic, not a measured unit. The LCD's glyphs
above 0x7F come from the HD44780's A00 character table; the five glyphs the OS loads into CGRAM at boot are named
by slot for the text readout (`board.cpp`, `glyph_codepoint`), with no bitmaps copied from the OS.
The text readouts map the whole A00 upper half to Unicode (`lcd_a00.hpp`, from the HD44780U data sheet's table:
katakana A0-DF, Greek and mathematical signs E0-FF, 0x5C as the yen sign, 0x7E/0x7F as arrows), so 219's decay
reads "∞+5 sec" and 675's ruler "千".

Assumed, not from a unit:
- **The output gain** (`board.hpp`, `kOutGain`, +16 dB): the service manual's alignment (102 DUAL SHIFT at 0 cents,
  all levels 0 dB, +4 dBm in) has "approximately +20 dBm" out, so the unit is unity at the -8 dB in and out its
  reset sets (battery RAM $0284-$0287, signed dB), and a fresh boot now leaves them there. Converter full scale
  at the input level's 0 dB stays the plugin's +-1.0 (+4 dBm there is 1 dB under it, the manual's THD
  condition), so the 16 dB sits after the mix MDAC; bypass stays unity. Measured: unity within 0.5 dB at -8 dB,
  +15.5 dB at 0 dB. Until 2026-12-21 the model had no such gain and the driver turned the masters to 0 dB at boot
  to make up for it. A session saved before ("H3") with its masters still
  all at 0 dB loads with them at -8 dB, so it sounds as it did.
- **Soft functions** (`menus.hpp`, `functions_first`, `add_functions`): a program that sets up soft functions
  ("feedback = 85.00" on 541 ECHO RAMP, owner's manual p. 9) opens on them. They are found by pressing PARAMETER
  until a page comes round again: if the first screen never does, it was the soft functions, and the menus start at
  the page before the cycle closes (PARAMETER from the soft functions leaves line 2 only partly redrawn: 651
  OCTAVE FILTERS). They become rows of their own, edited with FUNCTION, the soft key, the digits and ENT, and the
  driver tells their page from a menu page with the same labels by the program's soft-key hook ($603C).
- **The presets' types** (`h3000_machine.cpp`, `type_of`): the presets menu groups the programs by type. The SE
  2.16 numbers run in types already (500-534 modulation, 535-554 delays, 555-574 rooms, 575-589 halls and plates,
  590-604 reverb effects, 605-629 pitch, 630-675 special effects, 676-689 STRING MODELLER, 690-699 MIDI); the
  names of the runs are ours, as the owner's manual does not name them. The 200s (the older factory list) and the
  700s (the S-V ROM's) are alphabetical, not by type: each is put with its namesake in the 500s-600s where it has
  one, else by its name and algorithm, our reading. The menus show names in title case; the LCD keeps the ROM's.
- **The driver after a target changes on the selection screen** (`engine.hpp`, `typed_`): the OS takes three
  digits on "Selected Program : [nnn]" and then no more until ENT or CXL (seen in the emulation: presets stepped
  faster than they load left the driver typing into a screen that ignored it for 15-20 s). Where digits were
  typed there already, the driver leaves with CXL and opens a fresh one with PROGRAM.
- **Programs loaded without the keys** (`board.cpp`, `request_load`; `engine.hpp`, `direct_`): the host's program
  goes in through the OS's own load, not on the keypad. At the top of its main loop ($856B) the 6809 is sent to a
  stub the board maps at $4000 (unmapped on the unit) only while it runs; the stub does what the MIDI
  program-change handler does from the same loop ($A3E4: the battery RAM's page through $FA7C) and joins it at
  $A434 with the program number, which takes it through the OS's lookup ($88BB), set-up ($B069, $9E88) and load
  ($A262), the routine the OS's boot and its ENT on the program screen also end in. All 325 programs load this
  way and show the same screen and parameters as typed; the parameters are up in 1.2 s (median; typed 2.35 s). A
  load that has not landed in 3 s is typed as before. Unlike ENT, it shows no "Loading Program" screen, so the
  driver waits for the call to return, not for the screen. The stub is the emulator's: the unit has no such
  memory, and a user can only do this by MIDI, within the program-change map's range. A call that has started runs
  to its end: the 3 s fallback waits for it rather than typing into the OS's load; a request not started yet is
  dropped by a panel key or a give-up; a call not back in 10 s stops counting as busy (none has been seen).
- **Values the program moves itself** (`h3000_machine.cpp`, `moving_`; `HostImage::touched_at`): some programs
  move a parameter on their own (507 DGDLY+WAH+MICRO's cutoffs follow the input, as its LCD shows). Offered to the
  host as they moved, 30 times a second, a host's late echo of an older value read as the host moving it, and the
  driver chased the value on the panel for good (seen in Live). A slot whose value changes between two images
  with no key or knob in between is not offered again until the next load; its readout still moves. MIDI bytes
  count as a touch (a controller may move a parameter), and every load the OS makes counts as a load, the running
  program reloaded on the panel included (`HostImage::loads`: its "Loading Program" screen, or a call of ours), so
  the values such a reload puts back reach the host. Over all 325 programs 20 move values of their own (LFO-like
  pitch, delay, cutoff and width sweeps; 112 partly with the input): none then writes to the host or holds a key.
- **List names printed twice** (`menus.hpp`, `show`): the 103 algorithm's "deglitch" redraws the value the step
  before left, so its names came out one behind: swapped when the walk ran on 103, both alike on 238. Each value
  is now stepped to twice before it is read.
- **Readouts that look wrong but are the unit's** (checked on the running OS's LCD): 112 STUTTER's "left in",
  "right in" and "left out" read 48 dB with no gain heard (a -19 dBFS tone comes out at -19.6); the DENSE ROOM
  algorithm's "level1" reads "25 %     %", a stray '%' the OS leaves on that line.
- **Readouts of note ranges and spacing**: 100/101/111's "low note"/"highnote" read the half of the LCD's
  "D2 thru C6" they set, and a row is named with the LCD's spacing where the soft key's differs only in spaces
  ("apdelay1" reads "ap delay 1").
