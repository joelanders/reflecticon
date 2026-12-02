// The DP/2 as a kit::Machine: dp2::Engine (core/engine.hpp), the unit's own OS on an emulated HD6303
// loading its two ES5510s, at the unit's 35,720.9 Hz behind the kit's rate bridge.
//
// The program (2U preset 0-99) is loaded the way a MIDI controller loads it, a program change on
// channel 1; its readout is the name the unit's display shows, and the preset menu lists the 100
// names as the unit holds them. Per unit A and B: the bypass, as the unit's key on the panel; its mode
// (bypass passes the input dry, kill passes nothing), the configuration's "(b)ypass (k)ill" page; and 24
// parameter slots, the loaded algorithm's own entries in the order of its edit pages, each set through
// the OS's SysEx parameter change. The slots are soft: each row is named for its entry ("Decay", "LFO
// Rate") from a catalog of every algorithm made at boot, and shows its value ("2.15 sec"), both drawn
// by the OS's own page code on a side CPU (core/pagereader.h, core/catalog.h); an entry whose values are
// names ("Out-of-Phase" / "In-Phase") is a menu of them; a program load offers its values back to the
// host. INPUT 1, INPUT 2 and OUTPUTS are the front-panel pots around the
// converters. Stereo in, stereo out. Everything else (configurations, writing presets, the MIDI
// settings) is on the hardware panel, as on the unit, and is kept in the battery RAM with the session,
// edits included.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dp2plug {

const kit::MachineType& machine_type();

}  // namespace dp2plug
