# The Ensoniq cores the DP/4 and DP/2 share

Two emulator cores used by both `dp4/` and `dp2/`. No machine-specific code is here, and no ROM bytes.

| Here | What | Licence |
|---|---|---|
| `es5510/es5510.h`, `es5510/es5510.cpp` | the ES5510 (ESP) DSP, ported from MAME's `src/devices/cpu/es5510/`, which includes David Löwenfels' host DRAM fix (MAME PR #16705); its DOL rounding is Giulio Zausa's measurement of a real chip, and David Löwenfels reported the skip timing first (credits in `es5510/README.md`) | BSD-3 (Christian Brunschen), `es5510/LICENSE-mame-es5510` |
| `cpu6303/hd6303.hpp` | the HD6303 / MC6801-6803 host CPU, written after MAME's `src/devices/cpu/m6800/` | BSD-3 (Aaron Giles), `cpu6303/LICENSE-mame-cpu6303` |
| `analog.hpp` | new: the hook for an analog model around the converters (`dp4/core/analog_stage.hpp` plugs the DP/4's in); none set means the converters alone | the repository's |

Each folder's `README.md` is the core's own documentation, copied with it: the switches in
`ES5510::Options` and the evidence for each, and the 6303 core's model and checks. Where a README
names a "session" or a path such as `ensoniq/dp4/`, it means the private project the core comes from.

## Where they come from, and which copy is canonical

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/common/`),
byte for byte:

| Here | There |
|---|---|
| `es5510/` | `common/es5510/` (`es5510.h`, `es5510.cpp`, `README.md`) |
| `cpu6303/` | `common/cpu6303/` (`hd6303.hpp`, `README.md`) |

**The private project's copies stay canonical.** The checks that hold these cores to their references
need the units' ROMs and live there: the 6303 core is traced instruction by instruction against a
second, independent core (`common/cpu6303/check.sh`), and the ES5510 core renders the DP/4 and DP/2
programs against the earlier ports and MAME (`dp4/emu/check.sh`). Fixes are made there, checked, and
copied here whole; nothing is edited here first. A copy here that differs from the canonical one is a
mistake (a byte compare of the two folders shows it).

Changes made for the kit before this copy, in the canonical files:

- `hd6303.hpp`: the SCI receive queue is a fixed ring (`RxRing`, 1024 bytes) instead of a `std::deque`,
  so a machine can run on the audio thread without allocating. Same members as before; the 6303
  peripheral checks pass unchanged.
