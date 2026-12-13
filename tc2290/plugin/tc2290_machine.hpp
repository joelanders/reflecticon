// The TC 2290 as a kit::Machine: tc2290::Engine (core/engine.hpp), the whole unit running its own
// firmware (version 28.12), with one preset's worth of its front panel as plain parameters. A change
// is typed on the unit's keys by the engine's driver and read back from the firmware's RAM, which is
// what the readouts show.
//
// Parameters, under the panel's own names: PRESET; DELAY time, MOD; FEEDBACK LEVEL, HIGH and LOW cut,
// INV.; the OUTPUT VOLUMES (DELAY, DIRECT, DELAY+DIRECT, PAN) and INV.; PAN (DELAY-DIRECT, MOD); DYN
// (MOD, REVERSE); the MODULATION section's three sets (SPEED, DEPTH, WAVE FORM for DELAY, PAN and
// DYN); DELAY ON; INPUT GAIN as the plugin's Input. A preset chosen alone is recalled on the unit and
// its settings come back to the host (Panel::adopt).
//
// As parameters (easy mode) not offered: the SAMPLE and LEARN keys, the threshold specials (#10-#13,
// stored with a preset), the other specials, the ASSIGN keys, MIDI and the external effects. The
// hardware panel (tc2290_panel.hpp) reaches all of those through the unit's own keys; the battery RAM
// (all 100 presets and the specials) is the machine state saved with the session.
#pragma once
#include "../../shared/core/machine.hpp"

namespace tc2290plug {

const kit::MachineType& machine_type();

}  // namespace tc2290plug
