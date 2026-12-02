# Where the DP/4 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp4`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp4.h`, `core/dp4.cpp`, `core/panel.h` | `emu/dp4.h`, `emu/dp4.cpp`, `emu/panel.h` | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/pagereader.h` | `emu/pagereader.h` (2026-12-02) | the include path only. A unit's edit pages as the OS draws them, run on a side 6303 over a copy of the RAM; checked there against the real OS on every settable field of the 50 ROM 1U presets and six 2U/4U presets (`check.py pages`) |
| `core/analog.h`, `core/analog.cpp`, `core/analog_data.h` | the same in `emu/` | none. `analog_data.h` is generated there by `tools/gen_analog.py` from the DP/4+ analog board schematic (401025101 Rev D): filter taps and coupling poles, no ROM bytes |
| `core/analog_stage.hpp` | — | new: the analog model as an `ensoniq::AnalogStage` (`../../ensoniq/analog.hpp`) |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that loads configurations and presets by MIDI program change, the four inputs and outputs on the host's pair, hardware-panel keys and adopt, the battery RAM, the rate bridge) |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel) |

The shared cores (the ES5510 and the 6303) are in `../../ensoniq/` (see `SOURCE.md` there). The plugin
holds no ROM bytes: only sizes and SHA-256 hashes of the 1.15 OS and data EPROM images. Configuration
and preset names in the checks and readouts are what the unit's display shows, read at run time.

**The private project's copies stay canonical**: its checks (`emu/check.sh`: the ES5510 core against
the earlier ports and MAME, the OS boot, routing, the panel, the analog model's responses, and
allocation in real-time mode) need the ROMs and live there. Fixes are made there and copied here whole.

Before the copy, the project's machine gained what the kit needs to run it on the audio thread:
`set_realtime(true)` turns off the snapshots, MIDI-out log and unmapped-access counts that grow; the
key and knob queues are fixed rings; `midi_in(bytes, n)` takes a pointer; `load_ram()` restores a saved
battery image; `last_transfer_sample` tells when the OS has stopped writing to the ESPs. The project's
`rtcheck` counts no allocation from power-on through boot, loads, keys and audio in real-time mode,
with audio identical to the logging mode.

RAM addresses the wrapper reads, found by RAM diffs in both projects (not traced in the OS code):
`$51FF` (= `$520B`) the configuration loaded, `$49A5` the number on the digits (the configuration, or
the preset last loaded), `$4979` the configuration's unit arrangement; the name tables in
`core/pagereader.h` (configurations and the user's presets in RAM, the ROM presets in the data EPROM).

Traced in the OS code (2026-12-02): the SysEx parser (`$BBE0`; parameter change through `$B5F8`, virtual
keys), the unit structs at `$510D + u*$3C` (field list, values, bypass bit), the field records and the
page drawer (`$A7B6`) that `pagereader.h` runs.
