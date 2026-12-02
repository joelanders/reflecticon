# Where the DP/4 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp4`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp4.h`, `core/dp4.cpp`, `core/panel.h` | `emu/dp4.h`, `emu/dp4.cpp`, `emu/panel.h` | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/pagereader.h` | `emu/pagereader.h` (2026-12-02) | the include path only. A unit's edit pages as the OS draws them, run on a side 6303 over a copy of the RAM; checked there against the real OS on every settable field of the 50 ROM 1U presets and six 2U/4U presets, and on the configuration's own fields of seven configurations (`check.py pages`) |
| `core/catalog.h` | `emu/catalog.h` (2026-12-02, round 10) | none. Every algorithm's fields named from the OS's tables at boot, their lists, where the modulation pages start, and what a load will put in the units; checked there against the real OS's loads (`check.py pages`: 4033 fields, 131 lists, 55 algorithms with modulation pages) |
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
page drawer (`$A7B6`) that `pagereader.h` runs. The configuration's own struct is the fifth, at `$51FD`
(SysEx unit 4). Its fields include the units' "(b)ypass (k)ill" flags at `$497E-$4981` (0 = b, 1 = k). They
are fields 07-10 in 1 and 2 Source configurations, 05-08 in 3 Source and 03-06 in 4 Source, as the DP/4+
Reference Manual (OS 2.0, Section 3) lists them. On a bypass the OS fades the unit's dry and effect levels
(ESP GPRs `$7D`, `$7C` in config 43's routing code): to unity and 0 in b, both to 0 in k. It applies a
change of the flag to a unit that is bypassed already.

**The modulation pages are not slots.** 55 of the 62 algorithms end in two modulation routings, their last
8 fields: Mod1/Mod2 Src, Destination Parameter, Param Range Min and Max (`core/catalog.h`, `modulation`: the
first list field named "Mod..." whose names are the controllers). The OS's names for the sources, the same in
every algorithm, are "Off" and "Cntrl-1 MIDI Control#004", "Cntrl-2 MIDI Control#071", "Cntrl-3 MIDI Pitch
Bend", "Cntrl-4 MIDI Aftertouch", "Cntrl-5 MIDI Note Veloc", "Cntrl-6 DP4 Analog CV In", "Cntrl-7 DP4 Ftsw1
Toggle", "Cntrl-8 Mod Wheel #001": MIDI controllers, the rear CV input and footswitch 1. There is no internal
LFO or envelope among them. The plugin passes no MIDI to the unit, has no CV input and draws no footswitch, so
no source can move and a routing does nothing. The slots therefore stop at the last field before those pages:
23 per unit, the most any algorithm has (NonLin Reverb 1-3; `check_machine` section 9 prints the figure from the
catalog and checks every loadable algorithm). A few fields before them also pick a controller (3.3 sec DDL's
DelaySet, Tempo Delay's "FtSw 1 Tapping"); they stay, and do nothing for the same reason.

**The driver's timings (`core/engine.hpp`) are assumed, not derived from the OS.** Each guards one wait. All
of them held on every load the checks and shots make: the 52 configurations, the 300 1U/2U/4U presets
(round 10's editor sweep, 416 loads, none reported "did not take" or still loading) and `check_machine`.

| constant | value | what it guards | basis |
|---|---|---|---|
| `kTick` | 64 frames (1.8 ms) | how often the driver and the panel-key queue are polled | assumed: fine against the waits below |
| `kSettle` | 300 ms | a load counts as done once the ESPs see no host write for this long after the OS releases HALT: slots read, or edits sent, before that would see a half-loaded unit | assumed |
| `kMaxRamp` | 1.5 s | ... or this long after the HALT release, for a load whose writes never pause (the OS keeps writing while it ramps), so the driver is not held forever | assumed |
| `kGiveUp` | 2.5 s | a program change with no HALT this long after it was not taken (the unit's MIDI settings changed on the SYSTEM pages): the status says so and the driver goes on | assumed |
| `kHold` | 50 ms | a panel key's least time down, so the OS's key scan sees each press | assumed |
| `kQuiet` | 800 ms | panel keys quiet this long: the host adopts what the panel set, and the driver may send again, rather than typing over a key sequence the user is in | assumed |
| `kBatteryEvery` | 500 ms | how often the RAM is copied for the readouts and the session | a rate, not a timeout |
| `kEditGiveUp` | 1 s | a SysEx parameter change the RAM does not show this long after it went was not taken: the status says so | assumed |
| `ed_min_` | 0.32 ms a byte + 3 ms | the least gap before the next SysEx message | the bytes at MIDI's 31,250 baud (10 bits a byte, 0.32 ms: derived) and 3 ms more (assumed) |
| `kGlide` | 5 ms | level changes glide, no zipper noise | assumed |

**The latency the host is told (`Engine::latency`)** is the rate bridge, plus the dry path through the ESPs (1.5
machine samples), plus the analog model when it is on. The dry path was measured on the emulated board with config
43 and 1U 99 "No Effect" on every unit. Input 2 reaches output 2 one sample later: unit B, SER0 in, its program,
SER1 out to the DAC. Input 1 reaches output 1 two samples later: unit A's output goes to the DAC through B, over
the A SER3 -> B SER2 link, which `core/dp4.h` models a sample late after the DP/4+ digital sheets 5-8. The figure
is the mean of the two. Other configurations' dry paths run 1 to 3 samples.

The kit's latency check runs with that setting (`spec.dry`) and nothing skipped:
| host rate | the dry impulse peaks | told |
|---|---|---|
| 44.1 kHz | 117 | 117 |
| 48 kHz | 126 | 126 |
| 96 kHz | 235 | 235 |

Before round 10 the dry path was not counted, and the check was skipped.

**Endless tails (`Dp4Machine::tail_seconds`) are a list of entries, found by running them.**
- **The configurations:** all 52 were run with a burst. Three still sounded at 115 s, each while the unit that
  rings runs the configuration's own preset: 4 (PitchSwept Chain, unit A), 40 (DDL Plt Flanger, units C/D),
  49 (Lunar Self-Gen, units C/D; it sounds at about -35 dBFS with no input at all).
- **The menu's presets:** all 250 menu entries went through the kit's tail check, in slices
  (`DP4_TAIL_PRESETS`, round 6). Two never die away: 4U 24 (Vintage Tube Amp) and 2U 67 (Blazing Phaser). They
  count as endless on whatever unit they are set. Every other entry rang 21.9 s at most, within the fixed 30 s.
- **The 1U presets** are not in the menu. Round 10 ran all 100 on config 43's unit A (`DP4_TAIL_1U=1`):
  none is endless, and all die away within the fixed 30 s. The longest is 1U 49, with 14.74 s to spare.
- **What other settings get:**
  - An edited unit (the OS's mark, unit byte 0 bit 2) counts as endless, since an edit can take a decay far
    past 30 s.
  - Anything else gets the fixed 30 s, the longest decaying configuration (45) rounded up.
- **The list is keyed by entry number, not by content.** A user preset or configuration (0-49) rewritten on
  the panel keeps its entry's figure. So a rewritten 4U 24 still reports endless (over-reporting, harmless).
  An endless program written into another user entry reports 30 s unless the unit marks it edited, which
  under-reports; that case is a known gap.
- The rings depend on the presets' feedback settings, not on the algorithm alone. So the loaded algorithm
  cannot stand in for the list.

**The ES5510 model (`../../ensoniq/es5510/`, `ES5510Options::dp4()`, taken by `core/dp4.h`).** One chip, one
behaviour: the switches that describe the chip should be the same in the DP/2 and the DP/4, and only
`dram_words` belongs to the board. The switch table with the spec references is in
`../../ensoniq/es5510/README.md`. Here is each switch's reason. The DP/2 (`dp2/core/dp2.hpp`, `esp_options()`)
now takes the same `dp4()` with `dram_words` 64K; it used `dp2()` (MAME's arithmetic plus four host switches
and the skip timing), whose values are in the "DP/2 before" column:

| switch | DP/4 and DP/2 | DP/2 before | kind | reason |
|---|---|---|---|---|
| `dram_words` | 64K | 1M | board | one 64K x 16 DRAM (V53C664) per ESP on the DP/4(+) boards; the OS sets MEMSIZ $0000FF. The DP/2 OS also writes MEMSIZ $0000FF (and DLENGTH = DBASE = $FFFFFF) to both ESPs, so 64K words there too (its board's chip count is not checked: no DP/2 schematic). 1M is MAME's figure (the chip's whole address range), not a board's. |
| `skip_after_alu_write`, `host_transfer_at_end`, `host_status_real`, `host_pc_real`, `halt_dram_timed`, `dol_round` | as the DP/2 | | chip | already the same in both |
| `dil_alu_sign_extend` | false | true | chip | the ES5510's ALU is 24 bits wide. MAME's `int16 << 8` sets bits above 23 that the chip does not have, and so changes the carry of ADD/SUB/CMP for a negative DIL. |
| `spr_readback_low_ones` | true | false | chip | the DP/4 OS ORs $0F into the value it expects back from exactly DLENGTH, ABASE, BBASE and SIGREG before it compares (`esp_write_gpr`, $C5CB). So the chip returns those four bits as 1s. The DP/2 OS (U28 1.02) has the same routine at $C255-$C2D2 (ORAA #$0F at $C28A for $F5, $F6, $F7, $F9); it retries on a mismatch and raises error $32 past its limit, so under MAME's read-back it retried those four writes. |
| `delay_addr` | Masked | Mame | chip | **assumed**. Neither form is checked against a chip. Masked masks DBASE, the offset and DLENGTH to the MEMSIZ address bits and then adds. MAME adds first, so bits of DBASE below the address LSB can carry into the address. They differ only where those bits are set (the DP/4 OS sets DBASE = $FFFFFF) and the offset has fraction bits. Masked keeps a delay tap where the program put it whatever the unused DBASE bits hold. |

So the one model is `dp4()`'s chip switches, with `dram_words` set per board. **Agreed with the DP/2
session on 2026-12-02**: both machines now take `dp4()`, 64K each. Its regression (impulse renders of the
DP/2's 100 programs at 48 kHz, old against new): 87 bit-identical; 13 differ within ±0.3 dB of energy and 0.1 s
of the −60 dB point, except program 58 (2.61 -> 3.12 s). `dil_alu_sign_extend` and `dram_words` change none of
them; `spr_readback_low_ones` alone accounts for 5 (through the OS's retry timing), and `delay_addr` with the
read-back the other 8. So the DP/2 gives no evidence for or against masked addressing either: it stays
assumed. `ES5510Options::dp2()` has no user left in the repository (the private DP/2 emu keeps its own copy).

**OS 1.15 against the DP/4+ manual (OS 2.0).** No classic DP/4 musician's manual was found, so the DP/4+
Reference Manual is the reference, and these differences are known:
- A killed unit's red LED: the manual says it flashes, but 1.15 lights it solid in both modes (no blink
  command, no toggling).
- 1.15 has no System parameter #60, "Mix Outputs 3/4 into 1/2" (no such string in either EPROM).
- The plugin's "1/2 and 3/4" is the jack switching the manual describes (nothing in Output 3: outputs 3/4
  summed with 1/2), at the DP/4+ board's gain: POSTOUT3/4 through R374/R386 84.5k into outputs 1/2's summing
  nodes, against R394 84.5k feedback, so each pair at unity.

**Levels, confirmed by the DP/4+ manual** (Section 1, the front panel). The plugin's eight levels are the
keypad-display board's pots (sheet 3; `plugin/dp4_machine.cpp`), one per channel as on the unit: Input 1-4
(`input1`-`input4`) before each channel's converter, Output 1-4 (`output1`-`output4`) after each DAC, the
same pot model on each. Input 3/4's pots act on what feeds inputs 3/4 (inputs 1/2 when Inputs 3/4 is
"inputs 1/2"). The editor shows a channel's row only when it can be heard: inputs 3/4 only in a
configuration whose units hear them, outputs 3/4 only when Host hears includes them and not in a 4U
configuration (which mutes them).
- Maximum output, +19 dBu. The analog board's full scale at POSTIN is 7.45 Vpp, which is +10.6 dBu at
  unity; the output pot's +8.25 dB on top gives +18.9 dBu.
- Lowest input, −34.6 dBV. That is the −10 dBV nominal level less the input pot's +24.6 dB. From the
  board's labelled levels: full scale is +4 dBu in the +4 position at the labelled −0.55 dB pot setting
  (3.474 Vpp → 4.1 → 3.85 → 10.2 Vpp at the ADC). The −10 position has 11.76 dB more gain, so full scale
  there is −9.98 dBV, and with the pot at top (25.2 dB above the labelled setting) −35.1 dBV, within the
  0.55 dB of the labelled setting.
- The manual's highest input, +22 dBu, is not derived here.
