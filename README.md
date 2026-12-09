# reflecticon

This started as an emulation of one reverb machine from the service manual schematics: the 1978 Lexicon 224 (and 224x and 224xl).

I've since added thirteen more early reverbs and delay units:
* AMS RMX16
* AMS DMX 15-80s
* Klark Teknik DN780
* Ursa Major StarGate 323
* Quantec QRS
* Ursa Major Space Station SST-282
* Eventide SP2016
* Behringer REV2496 V-Verb
* Sony DRE-2000
* Ensoniq DP/4
* Ensoniq DP/2
* Ensoniq DP/Pro
* Korg DVP-1 (a voice processor)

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

The other machines:

<img width="750" alt="AMS RMX16" src="https://github.com/user-attachments/assets/67af41a7-9630-494a-a300-089af289269d" />

<img width="750" alt="AMS DMX 15-80s" src="https://github.com/user-attachments/assets/8bf985dc-8e50-4d45-ac1f-37a215967969" />

<img width="750" alt="Klark Teknik DN780" src="https://github.com/user-attachments/assets/237cf628-5f9e-473b-b2ec-21ced7c0e8b8" />

<img width="750" alt="Ursa Major StarGate 323" src="https://github.com/user-attachments/assets/fe4bdc3b-9cd6-493a-adfe-3246c625b98a" />

<img width="750" alt="Quantec QRS" src="https://github.com/user-attachments/assets/6d293b24-dc9d-488a-906b-99a4260d6eb8" />

<img width="750" alt="Ursa Major Space Station SST-282" src="https://github.com/user-attachments/assets/86128485-e288-4338-800f-4e1acba36057" />

<img width="750" alt="Eventide SP2016" src="https://github.com/user-attachments/assets/2ffd6600-9205-4b34-92ba-4dbe443614eb" />

<img width="750" alt="Behringer REV2496 V-Verb" src="https://github.com/user-attachments/assets/952a208f-f70a-49f7-8ed8-fceeda307fae" />

<img width="750" alt="V-Verb, easy controls" src="https://github.com/user-attachments/assets/1114163f-3208-4681-ac0c-bca6cba2b60f" />

<img width="300" alt="Sony DRE-2000" src="https://github.com/user-attachments/assets/dc5c483e-1a2a-42be-ba89-5a315dde9183" />

<img width="750" alt="Ensoniq DP/4" src="https://github.com/user-attachments/assets/105f0d6e-cc9b-474f-b2f2-1e40d7913854" />

<img width="750" alt="Ensoniq DP/2" src="https://github.com/user-attachments/assets/22420951-bb68-4169-ba47-d4409f939ffd" />

<img width="750" alt="Ensoniq DP/Pro" src="https://github.com/user-attachments/assets/191fff65-24db-409b-a492-7492e39c0755" />

<img width="750" alt="Korg DVP-1" src="https://github.com/user-attachments/assets/deba3fae-510f-48b4-a94b-9f25b25aba09" />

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
rmx16/  dmx1580/  dn780/  sg323/  qrs/  sst282/  sp2016/  vverb/  dre2000/  dp4/  dp2/  dppro/  dvp1/
  core/         the emulator
  plugin/       the plugin's machine definition and front panel
  tests/        check_machine: the machine against its ROMs
ensoniq/        the ES5510 and 6303 cores dp4/ and dp2/ share
shared/         code the machines above share: the plugin framework (JUCE), ROM recognition,
                threading, the hardware-panel API, host checks
web/            one web page for rmx16, dmx1580, dn780, sg323, qrs, sst282, sp2016, dre2000, dp4 and dp2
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
