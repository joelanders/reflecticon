# Where the DP/2 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp2`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp2.hpp`, `core/panel.h` | `emu/dp2.hpp`, `emu/panel.h` | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that loads presets by MIDI program change, hardware-panel keys and adopt, the battery RAM, the rate bridge) |
| `core/pagereader.h` | — | new (2026-12-02): a unit's edit pages as the 1.02 OS draws them (`$A441`), run on a side 6303 over a copy of the battery RAM; on the model of the DP/4's. Checked against the panel's own pages (the round-7 stepping through the edit pages, now retired) on program 2 and by `dp2_check_machine` |
| `core/catalog.h` | — | new (2026-12-02): every algorithm's entries, drawn at boot with `pagereader.h`, as the editor's names for the slots, and which of them are lists of names (menus) |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel: its key codes and LED numbers found by pressing each in the emulator and reading the display, its layout compared against the DP/2 User's Guide v1.0, pages 7, 8, 11 and 13; see `dp2_panel.hpp`) |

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

## Model choices

**The ES5510 model (`../../ensoniq/es5510/`, `ES5510Options::dp4()`, taken by `core/dp2.hpp` `esp_options()`).**
One chip, one behaviour: the DP/2 uses the DP/4's chip switches (the table and each switch's reason are in
`../../dp4/core/SOURCE.md`, "The ES5510 model", and `../../ensoniq/es5510/README.md`). Only `dram_words` belongs
to the board, and it is the same here:
- `dram_words` = 64K. The DP/2 OS writes MEMSIZ = $0000FF and DLENGTH = DBASE = $FFFFFF to both ESPs: 16 address
  bits, so 64K words of delay DRAM each (65536 / 35720.93 Hz = 1.83 s; 3.6 Sec Delay 2U uses both). No DP/2
  schematic is to hand, so the DRAM chips on the board are not checked.
- `spr_readback_low_ones` has the DP/2's own evidence too: the 1.02 OS's GPR write ($C255-$C2D2 in U28) writes the
  select twice ($A0), then for $F5, $F6, $F7 and $F9 alone ORs $0F into the low byte it expects ($C28A,
  `ORAA #$0F`), reads the register back ($80) and compares all three bytes. On a mismatch it writes again, up to a
  limit ($5D58), and past it reports error $32. The DP/4 OS does the same at $C5CB.
- `delay_addr` = Masked is assumed, as for the DP/4: nothing in the DP/2 decides between the two forms.
- Before 2026-12-02 the plugin used `ES5510Options::dp2()` (MAME's arithmetic and 1M words, kept for bit-identity
  with the private project's round-2 renders; the private project keeps it for that). The switch changed 13 of
  the 100 programs' impulse responses (48 kHz, 4 s after a 1 s settle; the other 87 are bit-identical): 36, 40,
  46, 58, 59, 74, 77, 81, 83, 86, 87, 92 and 98, each within 0.3 dB in energy, the -60 dB point within 0.1 s
  except 58 (2.61 to 3.12 s). Set back one at a time: `dil_alu_sign_extend` and `dram_words` change nothing;
  `spr_readback_low_ones` alone accounts for 40, 74, 77, 83 and 98 (the OS no longer writes those four registers
  again); in the other eight it and `delay_addr` both play a part.

**Endless tails (`plugin/dp2_machine.cpp`, `tail_seconds()`).** Infinity for programs 56 (30th St. Station) and
90 (Blazing Phaser), and for any program while a unit's edited flag is set; every other setting reports
`Info::tail_seconds`, 30 s.
- How the list was made (private project, round 5): the kit's tail procedure on all 100 programs as the unit
  holds them, 40 s each, then 115 s on the ones that rang to the end. 56 settles into a steady cycle at -65 dBFS
  and 90 keeps feeding back near -27 dBFS; both still sound at 115 s. Of the rest the longest is 69, Delay &
  Reverb 2, 21.3 s. `dp2_check_machine` runs the kit's tail check on 69, 56 and 90.
- Why by number: 50-99 are in ROM, so 56 and 90 are always the programs measured. A ring depends on the preset's
  feedback values, not on its algorithm alone (Versatile Hall's decay goes up to 250 s), so the algorithm
  cannot stand in for the list.
- An edited program reports no end, since its values can ring longer than any fixed figure. A user program
  (0-49, battery RAM) rewritten with an endless preset reports 30 s once written (the edited flag clears): a
  known gap that under-reports.

**The latency the host is told (`core/engine.hpp`, `latency()`).** The rate bridge plus the dry path through
the ESPs, 2.5 machine samples: with both units bypassed by the host, an impulse on input 1 comes out 1, 2 or 3
machine samples after the bridge, by configuration (13, 19 and 68 of the 100 programs; input 2 is unheard in all
100, which are 1 Src: Mono In). 2.5 is the mean, as the DP/4 tells its own; every configuration is within 1.5
machine samples (42 us), most within 0.5. `dp2_check_machine` section 6 checks it on program 69 at 44.1, 48 and
96 kHz. The kit's own latency check (section 3) is skipped: its dry setting goes in at the boot, where the DP/2
keeps the OS's bypass and Mix, and no program is dry by itself.

**The footswitch contacts (`plugin/dp2_panel.hpp`).** Panel codes 14, 6, 15 and 7 are the rear panel's
footswitch contacts 1-L, 1-R, 2-L and 2-R, found on the SYSTEM/MIDI pages "Footswitch 1-L =" to "2-R =" (31-34) by
setting each to Increment Preset in turn; `dp2_check_machine` section 5 checks them. Not drawn (rear panel).
