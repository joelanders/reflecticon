// The menus' types for the DP/4's and DP/2's presets: each preset filed under one heading, from the algorithms its
// units run. Neither OS keeps a type for a preset, as the DP/Pro's Effect Finder does (dppro_machine.cpp,
// effect_column), so each machine gives every algorithm one of these (our own reading of its name, a table in
// dp4_machine.cpp and dp2_machine.cpp) and a preset goes under the first, in this order, that one of its units runs:
//   Amp/Speaker   amps, distortion, wah, the speaker and rotating-speaker models (a guitar chain with a plate at
//                 its end is a guitar sound)
//   a reverb      by the kind of the first reverb unit: Hall, Plate, Room, Non-Lin (non-linear, gated and
//                 reverse), else Reverb (the DP/2's chorus, flanger and phaser reverbs)
//   Pitch/Mod     chorus, flanger, phaser, vibrato, tremolo, pitch shifters, ring modulation
//   Delay, Dynamics, EQ/Filter, Spatial (panners, the vocal remover), Utility (no effect, generators, tuners, tests)
// The same order as the DP/Pro's menus (a reverb before its chorus or delay), but for Utility last: a signal
// generator through a phaser is a phaser sound. So "Chorus & Plate" is a Plate, "Delay & Reverb 1" (a multi-tap
// delay into a plate) a Plate, "Studio Vocal" (compressor, pitch shift, delay, plate) a Plate, "MetalMaster Gtr"
// an Amp/Speaker. The menus gather each heading's presets (kit::grouped), in the order the list first has one.
#pragma once
#include <cstdint>
#include <string>

namespace ensoniq {

enum class Fx : uint8_t { Amp, Hall, Plate, Room, NonLin, Reverb, PitchMod, Delay, Dynamics, EqFilter, Spatial, Utility };

inline const char* fx_heading(Fx f) {
    switch (f) {
    case Fx::Amp: return "Amp/Speaker";
    case Fx::Hall: return "Hall";
    case Fx::Plate: return "Plate";
    case Fx::Room: return "Room";
    case Fx::NonLin: return "Non-Lin";
    case Fx::Reverb: return "Reverb";
    case Fx::PitchMod: return "Pitch/Mod";
    case Fx::Delay: return "Delay";
    case Fx::Dynamics: return "Dynamics";
    case Fx::EqFilter: return "EQ/Filter";
    case Fx::Spatial: return "Spatial";
    case Fx::Utility: return "Utility";
    }
    return "";
}

inline bool fx_reverb(Fx f) { return f >= Fx::Hall && f <= Fx::Reverb; }

// The heading for a preset whose units (in unit order) run algorithms of these types; "" for none.
inline std::string preset_heading(const Fx* units, int n) {
    auto rank = [](Fx f) { return fx_reverb(f) ? int(Fx::Hall) : int(f); };   // every reverb ranks as one
    int best = -1;
    for (int u = 0; u < n; u++)
        if (best < 0 || rank(units[u]) < rank(units[best])) best = u;   // the first unit of the best rank
    return best < 0 ? std::string() : fx_heading(units[best]);
}

}  // namespace ensoniq
