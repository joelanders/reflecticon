# Where the V-Verb core comes from

Copied on 2026-11-30 from the private V-Verb research project (`00-v-verb/`, branch `arm-interp`,
commit `0b1a5b7`): files only, no history. Only code written for that project and the two vendored
libraries below came over. That project also holds a Ghidra-based translation of the ARM firmware
and reference models built from the firmware's contents; none of that is here.

| Here | There | Changes |
|---|---|---|
| `arm7/arm7_core.c/.h` | `model/arm7/` | none |
| `arm7/vv_system.cpp/.hpp` | `model/arm7/` | the UART's queues are fixed rings (`ByteFifo`), `midi_in` takes a byte span and refuses what does not fit, MIDI out and the log reserved up front: nothing allocates while the unit runs |
| `arm7/vendor/skyemu/` | `model/arm7/vendor/skyemu/` | none: SkyEmu's `arm7.h` and `sb_types.h` (MIT), byte for byte, with its `LICENSE`, a `README.md` (source URL, commit) and `SHA256SUMS` |
| `sharc/sharc*.cpp/.hpp` | `model/sharc/` | the board's audio and SPI queues are fixed buffers (`IO_FRAMES` frames per block, a 16 K-word SPI ring), SPITX kept as the last value; the research harness's snapshot and poke-file loaders left out; the translator can be switched off while running (`Core::jit_run`) and falls back to the interpreter when the host gives no executable memory; the decode tables and two decoder lists no longer allocate once running; an EP DMA external index outside the SDRAM is wrapped to its 20 address bits where the research model stopped (`../NOTES.md` A6) |
| `sharc/third_party/` | `model/sharc/third_party/` | none: AsmJit 1.21.0 (zlib licence), its AArch64 backend and core only (see its `README.md`) |
| `sharc/tests/float_check.cpp` | `model/sharc/test/` | none; runs in the kit's `ctest` (needs no firmware) |
| `vverb_unit.cpp/.hpp` | `model/arm7/vv_unit.*`, `model/arm7/test/unit_sharc.cpp` | new: the coupled unit of the research project's stage-4 check (`unit_sharc`), without its audit and recording code; the research harness's link stub is now `Link` (boot-stream capture and write counting only) |

What was checked there before the copy, against the project's reference models (which stay
there): the SHARC interpreter and its translator bit-exact on 414 runs (all 200 memories on both
engines, four rates, the routings, live parameter changes, SPI, boot); the ARM system bit-exact
for every memory on both engines at four rates, the parameter sweep, MIDI program changes and
combis; and the whole unit (ARM and SHARC together, 151 675 DSP blocks: power-on, two program
changes, an impulse) bit-exact against the reference DSP model on the schedule the ARM produced.

Checked here after the copy (2026-11-30, `tests/check_machine.cpp` on v1.2): the power-on
memories and routing, memories and combis loaded by MIDI, delay memories run for 10 s, the
interpreter and the translator bit for bit, and the kit's checks. See `../NOTES.md`.
