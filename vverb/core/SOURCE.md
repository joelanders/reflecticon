# Where the V-Verb core comes from

Copied on 2026-11-30 from the private V-Verb research project (`00-v-verb/`, branch `arm-interp`,
commit `0b1a5b7`): files only, no history. Only code written for that project and the two vendored
libraries below came over; its Ghidra translation of the ARM firmware and its reference models
built from the firmware's contents stay there.

| Here | There | Changes |
|---|---|---|
| `arm7/arm7_core.c/.h` | `model/arm7/` | the core's state and i-cycle count readable, for skipping (below) |
| `arm7/vv_system.cpp/.hpp` | `model/arm7/` | fixed-size UART queues (nothing allocates while running); the LCD's two KS0108-style controllers and the LED word on the panel chain, new; skipping pure loops, new |
| `arm7/vendor/skyemu/` | `model/arm7/vendor/skyemu/` | none: SkyEmu's `arm7.h` and `sb_types.h` (MIT), with its `LICENSE`, `README.md` (source, commit) and `SHA256SUMS` |
| `sharc/sharc*.cpp/.hpp` | `model/sharc/` | fixed audio and SPI buffers; no snapshot or poke loaders; the translator can be switched off while running and falls back to the interpreter without executable memory; decoding allocates nothing once running; A6 below; `sharc_port.hpp` (new): portable fallbacks for MSVC |
| `sharc/vendor/` | `model/sharc/third_party/` | none: AsmJit 1.21.0 (zlib licence), core and AArch64 only (its `README.md`) |
| `../tests/float_check.cpp` | `model/sharc/test/` | none; in `ctest`, and run by the Windows CI job under MSVC |
| `vverb_unit.cpp/.hpp` | `model/arm7/test/unit_sharc.cpp` | the coupled unit of the research project's stage-4 check, without its audit code; the front panel, new |

Checked there against the reference models before the copy: interpreter and translator bit-exact
on 414 runs (all 200 memories on both engines, four rates); the ARM system bit-exact for every
memory, MIDI program changes and combis; the whole unit bit-exact against the reference DSP model
over 151 675 DSP blocks.

How it runs. The ARM boots from the flash image and boots the SHARC over the host link from the
stream it sends. Then, block by block: the ARM runs for a DSP block's time (16 frames at 96 kHz),
the SHARC runs one block, the DSP flag toggles. Memories and combis are Bank Select + Program
Change on the firmware's own MIDI channels into the emulated UART (320 us a byte); the front
panel's keys and encoders are bits in the firmware's panel chain, the LCD is what it writes to
its controllers, the LEDs the word it shifts out. Nothing writes the firmware's or the DSP's
memory. Power-on runs before the plugin plays: the firmware's own loads end at about 6.7 s of unit
time, then 2 s without a DSP write; about 2.5 s on an M2 Pro.

Settings (`plugin/vverb_machine.cpp`). Each engine's settings are host parameters, one per NRPN
number the firmware takes [S], sent on that engine's MIDI channel: its MIDI code (`c00105fc`) takes CC 99/98 as the number and CC 6
then 38 as a 14-bit value, and passes it to the running algorithm's own handler (`c0012fd8`), which
clamps it to that algorithm's maximum and applies it as an edit on the panel would. The numbers are
global (DECAY is 16 wherever there is one), so a parameter keeps its meaning across memories; 130
in all over the 14 algorithms, and a parameter the running algorithm lacks reads blank. The values
are read back from the firmware's RAM: after a memory load or a panel edit they are offered to the
host, and `state()` keeps them with the session, sent again once that memory is loaded. One NRPN
goes out per 4 ms of unit time (12 bytes on the wire), none during a load. Each setting's help names the algorithms
that take it, from the v1.2 tables (a fixed list in the source; the machine reads the tables at run time).

Readouts. A setting's readout is the display's text for it, made by the firmware's own code
[S]: each algorithm has a routine that draws one slot's value on the edit page (column, row,
slot, style; addresses in `vverb_machine.cpp`). It formats c0213d3c[c0200810 * 30 + slot] and
draws the number and its units through `c000055c` (x, y, text, length, style). `System::call`
(`vv_system.cpp`) runs that routine on the unit's own ARM core between DSP blocks: in System mode
with interrupts masked, below the current stack pointer, no devices running and no time passing.
Each call to `c000055c` is caught (its text kept) instead of run, and the core, the LCD, the
glue registers and the 4 KB of RAM below the stack pointer are then put back. The value and
c0200810 are set for the call and put back. The stack must be put back too: the firmware reads
stack it has not written, and with the call's stack writes left, memory loads stopped taking
effect [E]. `check_machine` 6b calls every slot of both engines at about 56 000 stopping points
(idle, during and after loads on all 14 algorithms, while the EDIT page redraws) and finds no RAM byte
changed (the calls write at most 832 bytes below the pointer), and runs two units on the same
input, one making the calls and one not, to the same audio, LCD, MIDI out, core and RAM. A text
can depend on the engine's other settings (a decay time on the size) and on state the firmware
works out after it has taken a value: DECAY's text (algorithms 0-7) ignores the value written for
the call and follows a decay the firmware derives about 1.5 ms after the table changes, and after
a load [E]. So any change to an engine's values makes all of its texts again, then once more 30 ms
later, and one text is made again every 4 ms of unit time round both engines; at most 4 per
`process()` call (1-75 us each). `check_machine` 7b loads memories 1-14 (one per algorithm) and
changes DECAY at 32- and 64-sample host blocks, and compares every readout with what a unit at
rest draws. The firmware takes an NRPN anywhere from a few ms to over a second after it arrives. The host's own
display of a value (an automation lane) is still the step number. Texts are made once at boot
too, with the core settled first, so the editor shows them before audio runs.

Editor. The plugin's editor shows only the settings the running algorithm takes (`Info::hide_unused`:
a setting with a blank readout is hidden, and the layout redraws when a load changes the algorithm),
one engine at a time behind Engine A / Engine B buttons (`Info::pages`, by the "A: " and "B: "
group prefixes). All 260 stay host parameters. With no flash image loaded only the memories and
In / Out show, above the ROM button. The boxes follow the firmware's own runs where it has them
(the compressor's slots in fours, Xover's three delay lines then its crossover, the envelope's
four), and the firmware's own EDIT tabs elsewhere: Gold Plate's four taps are its early
reflections (tabs ER1 and ER2, with ER diffusion), the delay and chorus have an input EQ (MIX tab)
and a feedback EQ (FDB tab, with the chorus's feedback, cross-feedback and its LFO modulation)
[E: every slot set by NRPN and the EDIT pages read back]. Bass, modulation and the V-Verb bands
are sub-headings inside their box. Low cut, high frequency and high gain filter the early
reflections' input on V-Verb (its ER tab; the reverb has three of its own) and the effect's input
in the other reverbs, so their sub-heading follows the algorithm. Numbered boxes stay in reading order
(Delay 1 before Delay 2, Taps 1-4 in turn). Every algorithm's page fits 982 points tall. The memories and combis are lists of their stored names. The
settings whose every value the display names (ER type, material, modulation type, the crossover
slopes, chorus mode, pan, the side-chain filter, X-mode) are lists too, of the running algorithm's
names, made by the same drawing routine at each value up to the slot's own maximum in the
firmware's table (past it the routine reads a neighbouring table: Hall's ER type 4 and 5 draw
LINEAR and RAND) [E]. Each slider ends at its slot's maximum in the running algorithm (pre-delay
150 of the parameter's 200 on V-Verb). The display's glyph 15 is a percent sign and 10 11
an infinity sign (a level at its bottom reads "-∞ dB"), as the LCD draws them [E].

Skipping. Most of the ARM's steps go to loops that wait: the firmware's scheduler finding no task
ready, and waits on the DSP flag. `vv_system.cpp` (`run_until`) finds such a loop while running,
from nothing but the core: a state that comes back after P steps with RAM as it was, no I/O
written and nothing time-dependent read. It then jumps whole periods up to the next event (timer,
MIDI byte, end of the DSP block). The result is the state that running every step gives;
`check_machine` 6 compares the two through power-on, loads, MIDI and panel use. It skips about 60 %
of the ARM's steps; the ARM's share of a core went from about 12 % to 4 %.

Tags: [S] from the firmware's code, [D] datasheet, [E] measured, [I] inferred, [?] assumed.
- A1 ARM speed: 16 steps per us (32 MHz bus from the UART divisor [D]). Only pacing depends on it.
- A2 the DSP flag (`0x1000101C` bit 3) toggles once per DSP block. The firmware waits on it after
  each link word [S]; nothing in the SHARC program drives it [E]. The real rate, and so the real
  load times, are unknown.
- A3 link bytes complete at once; SPI words reach the SHARC at block boundaries, 8 per block at most.
- A4 the converter status inputs read 0 (internal clock); A5 the clock setting in the flash image
  is used, never changed while running.
- A6 the delay memories (9, 10, 160 among them) build an external DMA address as
  (base + offset) AND 0x040FFFFF; once a line has gone round, 0x03FFFFF0 gives 0x000FFFF0, outside
  the SDRAM [S, E]. The model keeps the SDRAM's 20 address bits (0x040FFFF0, the line's last word).
  The research models stopped there.
- Inputs keep their top 24 bits (the unit's converters are 24-bit). Firmware RAM read: `c02004d8`
  rate, `c020079c/7a0/7a4` MIDI channels, `c0200680/684` current memories, `c020081c` routing,
  `c0200814/818` each engine's algorithm, `c0213d3c` their setting values (30 per engine), and each algorithm's table of
  {maximum, NRPN number, ...} per slot (addresses in `vverb_machine.cpp`) (v1.2 only; `power_on`
  refuses values out of range).
- Panel [E]: each key found by pressing its bit where it does something; encoders are quadrature
  pairs at bits 22-31 [S]; LED bits from what lights with each key and mode, the meters with the
  input. The 44.1/48/88.2 kHz and EXTERNAL LEDs' bits are inferred [I]; LIMITER's is not known.

CPU, one M2 Pro core, `process()` only (`check_machine` 6; the unit runs at its 96 kHz, so the
host rate changes only the resampling): translated 35-37 %, interpreted 58-60 % at 48 and 96 kHz.
The translator is built for arm64 only. Elsewhere (x86-64, Windows) the interpreter runs alone;
under MSVC with `sharc_port.hpp`'s fallbacks (forced on macOS with `SH_PORTABLE`: the same output
bit for bit as the native build on seven settings) it took 64-65 % here.

Trade-offs. The translator compiles code first reached after audio starts on the audio thread,
which allocates (about 1800 times loading memories 160 and 200). The interpreter never allocates
there, but its first run of new code can take more CPU than real time for a block (up to about
14 ms for 10.7 ms of audio).

`../tests/check_machine.cpp` checks all of the above that can be checked against the flash image.
