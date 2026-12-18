# Where the DN780 core comes from

Copied on 2026-11-11 from the private `dn780` project (`~/code/00-next-verilog-sim-explore/dn780`),
commit `54d28f3`:

| Here | There | Changes |
|---|---|---|
| `core/dn780.hpp` | `emu/core/dn780.hpp` | z80.h path; the 8279 display writes (`Firmware::display()`), which change no microcode or coefficient |
| `core/engine.hpp` | `emu/core/engine.hpp` | the kit's `RateBridgeT<64>` and `Mailbox` instead of local copies |
| `shared/chips/z80/z80.h` (`core/third_party/` until 2026-12-08) | `emu/fx/third_party/z80.h` | none (floooh, zlib licence; the notice is in the file and in `LICENSE-floooh-chips` beside it). One copy, for every Z80 machine |
| `core/ic44_hypothesis.bin` | `emu/fx/ic44_hypothesis.bin` | none; our own inferred image, also embedded in `dn780_machine.cpp` |

Checked after the copy (2026-11-11): the engine here gives bit-identical output to the original
at 44.1, 48 and 96 kHz on both ROMs, with random block sizes, a live decay change and a program
change. The evidence for what the emulator models, and how it compares with real units, stays in
the dn780 project (`emu/fx/README.md`, `notes/`).

**Output coupling (2026-12-18, `core/engine.hpp`, `kCouplingHz`).** Not in the copy: the engine now runs each
output through a first-order high-pass at 5 Hz after the D/A converter (`shared/core/coupling.hpp`), so it is no
longer bit-identical to the dn780 project's `emu/core/engine.hpp`; it matches that project's offline tool, whose
`dn780fx` adds the same 5 Hz first-order blocker "standing in for AC-coupled outputs" (`-D` removes it; `emu/fx/README.md`,
Converters), there at the output rate after resampling, here at the machine's. Without it every reverb program
held 3.5-4.9 LSB of DC at idle, which the truncating arithmetic leaves in the feedback loops, and passed it to the
host. Where the 5 Hz comes from: the service manual's audio I/O board (BRD 2641/2, p34; the dn780 project's
`notes/2026-11-10-0236-converter-trace.md`, Levels and Coupling) puts the converter's outputs through a trim stage,
then 470 uF + 470 uF back to back (235 uF) into the output transformer T3, whose primary inductance is not given, so
the schematic leaves the corner open; the spec's -2 dB at 20 Hz bounds the whole chain, input couplings included
(the front panel's 5 uF into at most 4.7k is already 6.8 Hz or more). A first-order 5 Hz section costs 0.26 dB
at 20 Hz, within that. The DAC to T3 is otherwise DC-coupled. The input couplings are not modelled (they act on the
host's DC, not the unit's).

The v2.2 parameter map behind `dn780_machine.cpp` (ranges, display digits, the clamp table at
1CA0, the factory table at 3701) is the dn780 project's `notes/2026-11-10-0244-v22-param-map.md`.

## Documents and thanks

- The service manual with full schematics, from synthxl (https://www.synthxl.com/klark-teknik-dn-780/).
