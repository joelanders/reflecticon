# Where the DP/2 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp2`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp2.hpp`, `core/panel.h` | `emu/dp2.hpp`, `emu/panel.h` | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that loads presets by MIDI program change, hardware-panel keys and adopt, the battery RAM, the rate bridge) |
| `core/pagereader.h` | — | new (2026-12-02): a unit's edit pages as the 1.02 OS draws them (`$A441`), run on a side 6303 over a copy of the battery RAM; on the model of the DP/4's. Checked against the panel's own pages (the round-7 stepping through the edit pages, now retired) on program 2 and by `dp2_check_machine` |
| `core/catalog.h` | — | new (2026-12-02): every algorithm's entries, drawn at boot with `pagereader.h`, as the editor's names for the slots |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel) |

The shared cores (the ES5510 and the 6303) are in `../../ensoniq/` (see `SOURCE.md` there). The plugin
holds no ROM bytes: only sizes and SHA-256 hashes of the 1.02 OS (U28) and code (U27) EPROM images.
Preset names in the checks and readouts are what the unit's display shows, read at run time.

**The private project's copies stay canonical**: its checks (`emu/check.sh`: the OS boot, the panel
protocol, the program loads against images captured from the OS, the 6303 core's peripherals) need
the ROMs and live there. Fixes are made there and copied here whole.

Before the copy, the project's machine gained what the kit needs to run it on the audio thread:
- `record_midi_out` and `record_unmapped` (both true by default) turn off the logs that grow;
- the key queue is a fixed ring (`hd6303::RxRing`), and `midi_in(bytes, n)` takes a pointer;
- `Panel` reserves its list of unknown commands when it is built.
With the logs off, nothing allocates after the machine is built (`dp2_check_machine`, the kit's
allocation checks). The project's `emu/check.sh` passes unchanged.
