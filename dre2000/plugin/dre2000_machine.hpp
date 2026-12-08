// The Sony DRE-2000 (v.02 firmware) as a kit::Machine: dre2000::Engine (core/dre2000.hpp) with the
// remote controller's keys as parameters, and each program's power-up state as a preset.
//
// A parameter change is typed into the firmware as the remote sends it (the function key, then UP or
// DOWN), so the firmware computes every coefficient itself; its register writes reach the DSP one
// per sample frame, as the hardware's commit slot takes them. A delay therefore slews to its new
// value, as on the unit. A program change loads the program afresh (the firmware resets the panel
// values to that program's own, and the host's are typed over them).
//
// The keys a program does not take (the firmware ignores them) read "" and leave the editor. The
// echo and delay programs use the LEVEL and DELAY TIME keys as K1 / K2 and T1 / T2 (the remote's
// green legends); they are separate host parameters with their own ranges.
//
// Mono in, stereo out: OUT-1 left, OUT-2 right, the DAC words negated (a real unit is non-inverting
// overall, while v.02's microcode inverts every path; core/SOURCE.md).
//
// Not yet: the remote's READ / WRITE memories, the LOW CUT / HIGH CUT keys (analog filters, not
// modelled), the BUZZER, a hardware panel view; the v.01 firmware.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dre2000plug {

const kit::MachineType& machine_type();

}  // namespace dre2000plug
