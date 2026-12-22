// The H3000 as a kit::Machine: h3000::Engine (core/engine.hpp), the whole unit (the 68A09 host and its
// OS, the three TMS32010 PELs, the delay memory, the converters and the analog path) running live behind
// the kit's rate bridge at the unit's 44.1 kHz.
//
// Programs go in the way a user's do, typed on the unit's own keys (PROGRAM, the number, ENT), and come
// back from the OS's battery RAM. The hardware panel (h3000_panel.hpp) reaches every key and the knob;
// the battery RAM is the machine state saved with the session. MIDI goes to the unit's MIDI IN.
#pragma once
#include "../../shared/core/machine.hpp"

namespace h3000plug {

const kit::MachineType& machine_type();

}  // namespace h3000plug
