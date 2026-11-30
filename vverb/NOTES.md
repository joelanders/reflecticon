# V-Verb (Behringer REV2496): notes

The whole unit runs from the user's v1.2 flash image (`rev2496_1-2.bin`, 512 KB): the ARM7TDMI
control firmware on SkyEmu's core (MIT, vendored unmodified) in a model of the Triscend A7S
system-on-chip, and the ADSP-21161 SHARC DSP program on our interpreter, with an AArch64
translator (JIT). The ARM boots from the flash, then boots the SHARC over the host link from the
stream it sends, exactly as the hardware does. Where the code came from: `core/SOURCE.md`.

Tags: **[S]** read from the firmware's code, **[D]** a datasheet (A7S TCH305-0001, ADSP-21161),
**[E]** measured, **[I]** inference, **[?]** unknown or assumed.

## What runs, and how it is driven

```
host audio --> rate bridge --> SHARC SPORT0 RX A/B ... SHARC program ... SPORT1 TX A/B --> rate bridge --> host
                                     ^ SPI (host link)
               MIDI bytes --> A7S UART --> ARM firmware (task 0: program changes, task 1: levels)
```

- **One DSP block at a time** (`Unit::run_block`): the ARM runs for the block's time, then the
  SHARC runs one block (to its main loop's poll of the audio DMA again; 16 frames in this
  program [E]), then the DSP flag toggles. Link words the ARM sent meanwhile are delivered to the
  SHARC as SPI-receive interrupts at the next block boundary; the word the ARM reads back is the
  SHARC's last SPITX value (the SPI handler writes SPITX on every word it takes [E]).
- **Pacing:** one block per 16 x 16e6 / fs ARM steps (2667 at 96 kHz), fs from the firmware's own
  rate setting in RAM. The plugin runs the unit at that rate and resamples to the host's.
- **Controls go in through the unit's real inputs.** A memory or combi is a MIDI Bank Select +
  Program Change on the firmware's own channel for engine A, engine B or the combis (read from its
  RAM), played into the UART at MIDI speed (320 us a byte). The firmware does the rest: it loads
  the DSP over the link with its own mute, switch and unmute. Nothing writes SHARC memory.
- **Audio words:** 32-bit, full scale 2^31. The input keeps its top 24 bits [?: the unit's
  converters are 24-bit by its specification; the converter chips and their filters are not
  modelled]. Input pair A and B, output pair A and B are the DSP's serial ports; in routing 0 (the
  power-on routing) input A goes through engine A to output A and input B through engine B to
  output B [E]. Which pair is the analog and which the digital connector is not known here.

## Startup

`MachineType::boot` powers the unit on and runs it until the firmware has loaded its power-on
memories into the DSP, before the plugin plays anything:

- reset into the flash (the A7S boot ROM and the CSL bitstream load before that are not
  modelled: the model starts at the system reset that follows them [D]);
- the bootloader checks the application and jumps to it at 440.8 ms [E]; the application brings
  up the DSP and sends the 5711-word boot stream; the SHARC reaches its main loop after 1 082 119
  instructions;
- the power-on loads: two bursts of DSP writes, 0.8-3.8 s (2910 writes) and 5.1-6.7 s
  (1412 writes: the rate task's first pass), then quiet [E]. The machine waits for 2 s with no
  write (`kPowerOnQuietMs`), so power-on ends at about 8.7 s of unit time;
- all that takes 3.2-4.3 s on an M2 Pro (`check_machine` 1), interpreted.

What the firmware restores is its own: memory 1 (V-VERB) on A, 2 (CONCERT HALL) on B, routing 0,
the 96 kHz internal clock: the settings in v1.2's flash image [E]. The plugin's defaults match.

Settings a session opens with are sent the same way before audio starts, and the unit runs on the
control thread until each load is done (500 ms without a DSP write), so the first block is
already the session's sound. Once audio runs, a change is sent from the audio thread and heard
as the unit does it (about a second of unit time to load a memory, muted by the firmware) [E].

The unit's real load times are not known: they depend on the DSP flag's rate (below).

## Assumptions [?]

- **A1 ARM speed:** 16 core steps per microsecond (32 MHz bus implied by the UART divisor [D];
  one step = an instruction or a pipeline refill). Only pacing depends on it.
- **A2 the DSP flag** (`0x1000101C` bit 3) toggles once per DSP block. The firmware waits on it
  after each link word (three edges) and after each coefficient set (32 cycles) [S]. The SHARC
  program never drives a FLAG pin [E], so its real source is unknown (probably a clock in the
  A7S's programmable logic, whose configuration is not decoded). Once per block is the fastest
  rate at which the SHARC (which takes SPI words at block boundaries) can answer a read before
  the ARM collects the reply; the real rate, and so the real load times, may differ.
- **A3 link timing:** each byte on the link completes at once; SPI words reach the SHARC only at
  block boundaries, at most 8 per block.
- **A4 converter status inputs** read 0 (internal clock): the external-clock and input-rate paths
  are not exercised.
- **A5 no live rate change:** the firmware's clock setting from the flash image is used; changing
  it (which re-initialises the DSP into another main loop) is not modelled.
- **A6 EP DMA outside the SDRAM.** The delay algorithms (memories 9, 10 and 160 among them) keep
  their delay lines in the SDRAM and move taps with external-port DMA. Once a line has gone round
  (about 3 s in), the program builds a tap address as (base + offset) AND 0x040FFFFF; when the sum
  borrows below the SDRAM base, 0x03FFFFF0 AND 0x040FFFFF gives 0x000FFFF0, not the line's last
  word 0x040FFFF0 [S, E]. What the part does with an external index there is not known here. The
  model takes the SDRAM to see only its 20 address bits (as it already does for a burst past the
  top), which lands on 0x040FFFF0. Before this the emulation stopped there; the research project's
  reference models stop there too, so no long run of a delay algorithm had been checked.
  `check_machine` 2 runs these memories for 10 s on each engine.
- **24-bit input** (above).
- **Firmware RAM addresses** the machine reads (v1.2 only; observation, nothing is written):
  `c02004d8` rate index, `c020079c/7a0/7a4` MIDI channels of A, B and the combis,
  `c0200680/684` the current memory of A and B, `c020081c` the routing. `power_on` refuses a
  rate or channel out of range. Another firmware version would need its own.
- **Flash records** read for names and combis (the firmware's layout, read at run time from the
  user's image): memories at `0x60000` (25 per 4 KB sector, 0xa0 bytes, name at +0x80, marker
  `CD 'P'`), combis at `0x5c000` (50 per sector, 0x50 bytes, A/B memories in words 0/1, routing in
  word 10, name at +0x2c, marker `CD 'C'`).

## JIT

The translator is an accelerator of the interpreter, not a second model: it gives the same
result bit for bit (`check_machine` 3, and 414 runs in the research project). It is built where
the target has an arm64 slice (Apple silicon, Linux on 64-bit ARM). The `DSP emulation`
parameter switches it off while running; if the host refuses executable memory (a hardened host
without the JIT entitlement), the translator gives up and everything is interpreted.

**On the audio thread.** The translator compiles a region of SHARC code the third time it is
entered. Power-on runs on the control thread, so the code it reaches is compiled there. Code
first reached after audio starts (another algorithm's kernel) is compiled on the audio thread,
which allocates and takes some time once. `check_machine` 2: loading A 50, 120, 160, 200 and 30
while audio runs, the translated machine allocated 1796 times on the audio thread (memories 160
and 200: algorithms the power-on memories do not use), and its slowest 512-sample block took
6.0 ms of CPU for 10.7 ms of audio [E]. The interpreter allocates nothing on the audio thread
(decode tables are kept spare for it), but runs code it has not run before slowly: its slowest
blocks in the same loads took 8.6-13.9 ms of CPU, more than the audio they make [E]. The cause is
not measured; the decoding of instructions on first run is the likely one [I]. Hosts that
mind either can load the memories before starting playback (`set_params` before audio loads on
the control thread).

## CPU [E]

`check_machine` 5: one thread, `process()` only, 10 s of noise in 512-sample blocks, memories 1
and 2 (both engines running), M2 Pro (shared with other work; about +-2 points). The unit always
runs at its own 96 kHz, so the host rate changes only the resampling.

| host rate | translated | interpreted |
|---|---|---|
| 48 kHz | 43-45 % | 66-69 % |
| 96 kHz | 43-46 % | 67-72 % |

(Two runs each.)

Of the translated figure, the ARM is about 12 % of a core and the translated SHARC about 30 %
(measured on the unit alone, without the machine and the rate bridge) [E]. The ARM runs 16 M
steps per second of unit time, mostly in the firmware's idle loop. On x86-64 (Intel Macs, Linux) only the interpreter is built.

## Findings, not used

- **MIDI CC.** Probing every controller on the three channels: only CC 38, 96 and 97 do
  anything, and only on the engine channels. They set engine A's (or B's) output level words
  (`0x53340/1`, `0x53350/1`): CC 38 at 100 gives 1.0, at 10 about -51 dB; 96 and 97 step it up
  and down. That looks like the firmware's data-entry path on whatever parameter is selected
  (the level, with nothing selected on the panel), so it is not offered as a control. NRPN/RPN
  selection (CC 98/99/100/101 then 6) did nothing.
- **The `.syx` update.** The firmware update carries the application only; the bootloader and
  the memories come from the flash image. The research project played the `.syx` into the
  emulated MIDI port and got the flash's application back byte for byte, but a flash image is
  still needed for the rest, so the plugin asks for the flash image only.

## Not done (follow-ups)

- **Front panel and LCD.** Editing a memory's parameters, the routing outside a combi, storing,
  the setup pages: the unit does these on its panel. The panel's keys and encoder reach the
  firmware through the modelled shift chain, but their mapping is not tested, and the two
  KS0108-style LCD controllers are not modelled, so a panel would be blind. That needs the LCD
  model and a kit panel element for a pixel display.
- **Clock rate** (A5), external clock.
- **Windows:** the core uses `__int128`, `[[clang::musttail]]` and GCC builtins; the Windows
  plugins are built with MSVC. Building them with clang-cl, or portable fallbacks, would fix it.
- **The web page:** the interpreter alone needs about two thirds of a core natively; in
  WebAssembly it would not keep up.
- **Presets:** none yet (the unit's 200 memories and 200 combis are the parameters).
