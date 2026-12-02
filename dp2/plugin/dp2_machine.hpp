// The DP/2 as a kit::Machine: dp2::Engine (core/engine.hpp), the unit's own OS on an emulated HD6303
// loading its two ES5510s, at the unit's 35,720.9 Hz behind the kit's rate bridge.
//
// One parameter, the program (2U preset 0-99), loaded the way a MIDI controller loads it: a program
// change on channel 1. Its readout is the name the unit's display shows. Stereo in, stereo out; each
// preset holds its own mix of effect and direct sound. Everything else (configurations, editing,
// writing presets, the MIDI settings) is on the hardware panel, as on the unit, and is kept in the
// battery RAM with the session.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dp2plug {

const kit::MachineType& machine_type();

}  // namespace dp2plug
