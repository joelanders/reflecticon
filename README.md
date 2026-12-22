# reflecticon

This started as an emulation of one reverb machine from the service manual schematics: the 1978 Lexicon 224 (and 224x and 224xl).

I've since added sixteen more early reverbs and delay units:
* [AMS RMX16](#ams-rmx16)
* [AMS DMX 15-80s](#ams-dmx-15-80s)
* [Klark Teknik DN780](#klark-teknik-dn780)
* [Ursa Major StarGate 323](#ursa-major-stargate-323)
* [Quantec QRS](#quantec-qrs)
* [Ursa Major Space Station SST-282](#ursa-major-space-station-sst-282)
* [Eventide SP2016](#eventide-sp2016)
* [Behringer REV2496 V-Verb](#behringer-rev2496-v-verb)
* [Sony DRE-2000](#sony-dre-2000)
* [Ensoniq DP/4](#ensoniq-dp4)
* [Ensoniq DP/2](#ensoniq-dp2)
* [Ensoniq DP/Pro](#ensoniq-dppro)
* [Korg DVP-1](#korg-dvp-1) (a voice processor)
* [Eventide H949 Harmonizer](#eventide-h949-harmonizer)
* [Eventide H910 Harmonizer](#eventide-h910-harmonizer)
* [TC Electronic TC 2290](#tc-electronic-tc-2290)

The Lexicon 224 has a web demo (you still need to supply the ROMs): https://joelanders.github.io/reflecticon/

* Makers and model names are named only to say what is emulated. This project is not affiliated with
or endorsed by any of them or their owners.

The Lexicon 224 is still the most interesting to me.

[Biography of the machine's designer](https://www.davidgriesinger.com/biographies/) (with photo of him prototyping on the bench!).

I'm still not sure what's more impressive: designing the reverb *algorithms* that sound good ~50 years later (presumably initially without realtime rendering hardware) or
designing and building the *machine* that runs the algorithms. 1975-1978 predates DSP chips by a few years, so David Griesinger built a
programmable DSP out of a few boards of 7400 series TTL logic chips. An 8080 host computer writes ~100 32-bit instructions to a shared
Writable Control Store, and these run in a straight line once per audio frame. Throughput is one Delay Memory access and one MAC per instruction.

The web demo:

<img width="750" alt="The web page" src="https://github.com/user-attachments/assets/c0db1bfa-9a64-4a50-8ab3-c72e130a686f" />

The plugin:

<img width="560" alt="The plugin" src="https://github.com/user-attachments/assets/230c2c7c-5f06-43e8-8b63-90de70f8466e" />

The plugin's hardware view (the 224's control head, and the 224XL's LARC):

<img width="280" alt="The 224 control head" src="https://github.com/user-attachments/assets/a58cdeec-49b2-43c3-b6c8-77c14cbbab32" /> <img width="280" alt="The 224XL LARC" src="https://github.com/user-attachments/assets/111c6758-bf81-420f-8674-5af70d3eb166" />

The other machines:

#### AMS RMX16

<img width="750" alt="AMS RMX16" src="https://github.com/user-attachments/assets/15916a50-e88b-433b-9000-13aaf2bc6a3c" />

<img width="750" alt="AMS RMX16, easy controls" src="https://github.com/user-attachments/assets/086f13cf-b8c1-416e-9efb-8063a6226aea" />

#### AMS DMX 15-80s

<img width="750" alt="AMS DMX 15-80s" src="https://github.com/user-attachments/assets/f4f95e38-3b15-4ffc-be17-c2afdd4eaf2b" />

<img width="750" alt="AMS DMX 15-80s, easy controls" src="https://github.com/user-attachments/assets/2b28f899-6759-454e-b701-6d4805c3832b" />

#### Klark Teknik DN780

<img width="750" alt="Klark Teknik DN780" src="https://github.com/user-attachments/assets/17b84b20-d8cb-4149-81e4-bfd18e6a654e" />

<img width="750" alt="Klark Teknik DN780, easy controls" src="https://github.com/user-attachments/assets/c0eaf0f1-2b71-470c-b5a6-29164812cb1e" />

#### Ursa Major StarGate 323

<img width="750" alt="Ursa Major StarGate 323" src="https://github.com/user-attachments/assets/69584c99-5b3f-409b-952b-ed4ff2244d09" />

<img width="750" alt="Ursa Major StarGate 323, easy controls" src="https://github.com/user-attachments/assets/861c7bde-1dab-4700-9efe-542aa309d1bb" />

#### Quantec QRS

<img width="750" alt="Quantec QRS" src="https://github.com/user-attachments/assets/a690fa9f-a1b2-4b1d-b48a-6af28cacea3a" />

<img width="750" alt="Quantec QRS, easy controls" src="https://github.com/user-attachments/assets/4141cb54-dd50-4612-b284-d5fb40537a12" />

#### Ursa Major Space Station SST-282

<img width="750" alt="Ursa Major Space Station SST-282" src="https://github.com/user-attachments/assets/a2b0222e-ef37-4ae8-8c5f-7de19642c91c" />

<img width="750" alt="Ursa Major Space Station SST-282, easy controls" src="https://github.com/user-attachments/assets/498c774f-b9cc-44c7-ba79-43f9550946f5" />

#### Eventide SP2016

<img width="750" alt="Eventide SP2016" src="https://github.com/user-attachments/assets/216df18e-2beb-4f66-adf8-1aa6f8fa916c" />

<img width="750" alt="Eventide SP2016, easy controls" src="https://github.com/user-attachments/assets/039dda0d-5a87-40d3-8047-4c81afea11f2" />

#### Behringer REV2496 V-Verb

<img width="750" alt="Behringer REV2496 V-Verb" src="https://github.com/user-attachments/assets/5d591249-63a7-44a0-89af-7b48910febda" />

<img width="750" alt="Behringer REV2496 V-Verb, easy controls" src="https://github.com/user-attachments/assets/c2348e85-2abe-4cd1-a9fb-921791123aca" />

#### Sony DRE-2000

<img width="300" alt="Sony DRE-2000" src="https://github.com/user-attachments/assets/5693e6b6-e0c4-4ffc-9be9-91bd2f327367" />

<img width="750" alt="Sony DRE-2000, easy controls" src="https://github.com/user-attachments/assets/b2c868c8-c02a-477d-bd27-06117d9f2878" />

#### Ensoniq DP/4

<img width="750" alt="Ensoniq DP/4" src="https://github.com/user-attachments/assets/b47acb20-fcca-4831-8c81-d8c1845e03e5" />

<img width="750" alt="Ensoniq DP/4, easy controls" src="https://github.com/user-attachments/assets/ac63e129-e620-40b8-84d3-1a6dcd93ab61" />

#### Ensoniq DP/2

<img width="750" alt="Ensoniq DP/2" src="https://github.com/user-attachments/assets/c056f61b-b97e-4eb0-9d5c-e73dab27f016" />

<img width="750" alt="Ensoniq DP/2, easy controls" src="https://github.com/user-attachments/assets/2e1427c3-387e-4ff7-939f-74192555f300" />

#### Ensoniq DP/Pro

<img width="750" alt="Ensoniq DP/Pro" src="https://github.com/user-attachments/assets/0fb64740-6274-422e-999e-09de54b9e01f" />

<img width="750" alt="Ensoniq DP/Pro, easy controls" src="https://github.com/user-attachments/assets/5adee4aa-ee46-4023-b7eb-65a1f0984f72" />

#### Korg DVP-1

<img width="750" alt="Korg DVP-1" src="https://github.com/user-attachments/assets/6db93169-1b24-4437-9b58-a9810d26d7e6" />

<img width="750" alt="Korg DVP-1, easy controls" src="https://github.com/user-attachments/assets/45eabdfe-704d-4f09-a963-3c3db9c05a9e" />

#### Eventide H949 Harmonizer

<img width="750" alt="Eventide H949 Harmonizer" src="https://github.com/user-attachments/assets/c05ac7f6-113a-43c5-a9f2-0873a6f76ba9" />

<img width="750" alt="Eventide H949 Harmonizer, easy controls" src="https://github.com/user-attachments/assets/bc9a9929-42ff-4226-a786-5b5a329befe1" />

#### Eventide H910 Harmonizer

<img width="750" alt="Eventide H910 Harmonizer" src="https://github.com/user-attachments/assets/f73a296f-808c-499f-a734-f52446e937d2" />

<img width="750" alt="Eventide H910 Harmonizer, easy controls" src="https://github.com/user-attachments/assets/da4bc741-9a07-406c-95c0-3fe49f992aef" />

#### TC Electronic TC 2290

<img width="750" alt="TC Electronic TC 2290" src="https://github.com/user-attachments/assets/b8dc22ee-93a8-45e0-90eb-b28a36559f21" />

<img width="750" alt="TC Electronic TC 2290, easy controls" src="https://github.com/user-attachments/assets/7494213d-cc01-42c3-adca-59d1651e8271" />

## What's inside each one

"Control" is whatever runs the panel and sets up the audio side; "Audio" is what processes the samples.

* Lexicon 224
  * Control: 8080
  * Audio: TTL; ~100 32-bit instructions run once per sample from a writable control store, each doing one delay-memory access and one multiply-accumulate
* AMS RMX16
  * Control: 8085
  * Audio: TTL, on the same boards as the DMX 15-80
* AMS DMX 15-80s
  * Control: 8085
  * Audio: TTL delay memory; each pitch-change board is an 8086 with only RAM, its program uploaded from the extender ROM
  * Pitch: one read pointer moves through ~100 ms of memory at the pitch ratio. When it has to jump back, it lands on a zero crossing (the one that ends the longest gap between crossings, a rough guess at the waveform's period). No crossfade: our ROM predates the deglitch card
* Klark Teknik DN780
  * Control: Z80, which works out the microcode and coefficients for each program and its settings
  * Audio: TTL, sequenced by a timing PROM that was never dumped (we inferred its contents)
* Ursa Major StarGate 323
  * Control: none, just TTL and PROMs
  * Audio: TTL; delay taps come from PROMs, a 15-bit SAR converter, modulated delay times, and the feedback goes through analog filters
* Quantec QRS
  * Control: a TTL sequencer microcoded from a 2716
  * Audio: bit-serial TTL (Am25LS14 serial multipliers)
  * Reverb: 16 comb filters, each with an allpass
* Ursa Major Space Station SST-282
  * Control: none, just TTL and PROMs
  * Audio: TTL; 24 taps from a PROM, with the feedback through the analog path
* Eventide SP2016
  * Control: unknown (its OS ROM isn't dumped)
  * Audio: microcoded TTL. Each program is a ROM holding bytecode that turns the knob settings into microcode
* Behringer REV2496 V-Verb
  * Control: ARM7
  * Audio: ADSP-21161 SHARC, running the real firmware (with a translator to native code for speed)
* Sony DRE-2000
  * Control: Z80
  * Audio: microcoded Am2901 bit-slice ALU plus a 16x16 multiplier
* Ensoniq DP/4, DP/2
  * Control: 6803
  * Audio: ES5510 (ESP) chips, four in the DP/4 and two in the DP/2
* Ensoniq DP/Pro
  * Control: 68340
  * Audio: two ES5511 (ESP2) chips; as far as we know no other emulator runs this chip
* Korg DVP-1
  * Control: µPD7811
  * Audio: two TMS32010s
  * Pitch: each of five voices has one read pointer with linear interpolation. Every 256 samples the DSP looks for "marks": zero crossings that best match a short template, so the marks all land at the same point in the waveform's cycle. When the pointer reaches a mark it jumps to an earlier or later mark, which is a whole number of periods away, so the splice lines up, with only a 3-sample crossfade
  * Vocoder: repeats grains of the input at the period of the note played
* Eventide H949 Harmonizer
  * Control: TTL logic, no microprocessor
  * Audio: an Am2901 bit-slice processor running 80 micro-steps per sample from PROMs
  * Pitch: two read pointers sweep a 25 ms window. The processor puts their samples in a FIFO, and a VCO pops them at the pitch ratio, so the output clock sets the pitch. Algorithm 1 crossfades the two pointers with a triangle so a pointer is silent when it wraps (smooth, but colours the sound). Algorithm 2 plays one pointer and cuts to the other (cleaner, but glitches more often the further from 1:1)
* Eventide H910 Harmonizer
  * Control: none, and no ROMs: hard-wired 74C/74S logic with an ECL clock
  * Audio: the same logic, writing at a fixed rate and reading on a VCO clock
  * Pitch: when the read pointer wraps it jumps 1024 samples, wherever the waveform happens to be. Two outputs, one 512 samples behind the other, are crossfaded with a triangle (done in the DAC's reference voltages) so each jump happens while that output is faded out
* TC Electronic TC 2290
  * Control: 6803
  * Audio: no arithmetic at all; a 1-bit delta-modulation stream (about 1 MHz) stored in DRAM, with a VCO clock for modulation

## Layout

```
224/
  8080                 I made an 8080 emulator with https://github.com/floooh/chips
  sbc                  The board with the 8080 on it
  emulator             All the boards brought together
  juce-plugin          JUCE plugin
  analog               SPICE simulations of analog parts
  gate-level-verilog   1:1 with the chips on the schematics
  board-level-verilog  Higher abstraction level
  isa-level-verilog    Highest abstraction level
  isa-level-cpp        The fast version
  schematics
  web-demo
rmx16/  dmx1580/  dn780/  sg323/  qrs/  sst282/  sp2016/  vverb/  dre2000/  dp4/  dp2/  dppro/  dvp1/  h949/  h910/  tc2290/
  core/         the emulator
  plugin/       the plugin's machine definition and front panel
  tests/        check_machine: the machine against its ROMs
ensoniq/        the ES5510 and 6303 cores dp4/ and dp2/ share (tc2290/ runs on the 6303 too)
shared/         code the machines above share: the plugin framework (JUCE), ROM recognition,
                threading, the hardware-panel API, host checks
web/            one web page for rmx16, dmx1580, dn780, sg323, qrs, sst282, sp2016, dre2000, dp4, dp2, h949 and tc2290
```


## Building

The 224: `make help` in `224/` lists the targets. Your ROMs go in `224/firmware/`.

The others, from this folder (JUCE 8 is fetched unless you point at a copy):

```
cmake -S . -B build -G Ninja [-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE]
cmake --build build
build/rmx16/rmx16_check_machine <folder with your RMX16 ROMs>
sh web/build.sh && python3 -m http.server -d web/page 8323
```

See [`shared/README.md`](shared/README.md) and [`web/README.md`](web/README.md).

## License

AGPL-3.0. Third-party code keeps its own licence (see the `LICENSE-*` files beside it).
