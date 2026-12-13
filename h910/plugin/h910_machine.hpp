// The Eventide H910 Harmonizer as a kit::Machine: h910::Unit (core/unit.hpp: the HD910 board's slot logic,
// the HA920 analog path, the 303A companders and the feedback loop, all from the technical manual's
// schematics; the unit has no ROMs) with the front panel's controls as parameters.
//
// The front panel is the whole user interface of the unit: knobs, push-on / push-off and interlocked
// buttons, and the PITCH RATIO readout. Every control is a host parameter under its own name; the hardware
// panel (h910_panel.hpp) draws them, and its buttons ask for parameter changes (adopt_through_params).
//
// Mono in (the unit's one input), OUT 1 on both outputs. Levels: host full scale at the input is +4 dBm,
// the level that just reaches the converter's full scale with INPUT LEVEL fully clockwise (the alignment's
// LIMIT point); the output is scaled so that the unit passes a 1 kHz tone at its own level there.
#pragma once
#include "../../shared/core/machine.hpp"

namespace h910plug {

const kit::MachineType& machine_type();

}  // namespace h910plug
