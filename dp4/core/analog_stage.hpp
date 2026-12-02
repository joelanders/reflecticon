// The DP/4's analog model (analog.h, from the DP/4+ analog board schematic) as an ensoniq::AnalogStage,
// for dp4::Engine::set_analog(). Four channels at the machine rate, oversample 1 (its 4x output keeps the
// images above fs/2, which would need a second resampler to the host's rate). Not on by default: the
// plugin runs the converters alone until the user decides (dp4/plugin/dp4_machine.cpp, kAnalog).
#pragma once
#include "analog.h"
#include "../../ensoniq/analog.hpp"

namespace dp4 {

class AnalogModel final : public ensoniq::AnalogStage {
public:
    explicit AnalogModel(Analog::Level level = Analog::Level::Minus10) : level_(level) {}
    void reset(double, int, int) override { a_.setup(level_, 1, true); }
    void adc(const float* in, int16_t* codes) override { a_.adc_interleaved(in, 1, codes); }
    void dac(const int16_t* codes, float* out) override { a_.dac_interleaved(codes, 1, out); }
    double latency() const override { return a_.latency_in() + a_.latency_out(); }

private:
    Analog::Level level_;
    Analog a_;
};

}  // namespace dp4
