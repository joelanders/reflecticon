// kit::Coupling: a coupling capacitor into its load, the first-order RC high-pass that keeps a unit's DC off its
// output jacks. For machines that model no analog output stage of their own: their fixed-point loops leave a few
// LSB of DC at idle (truncation and rounding held in a feedback path), which the hardware's coupling blocks and a
// bare converter model would pass to the host. Per channel, at whatever rate it is run (the machine's).
//
// The discrete RC section (backward Euler): y[n] = a * (y[n-1] + x[n] - x[n-1]), a = RC / (RC + T), with
// RC = 1 / (2 pi fc). Unity at fs/2, -3 dB at fc for fc well below fs; no latency (its phase lead at 20 Hz is
// what the capacitor's would be). Audio thread: no allocation; reset() and setup() from the control thread.
#pragma once
#include <cmath>

namespace kit {

template <int N>
class Coupling {
public:
    // fc in Hz at the rate fs it will run at; clears the state.
    void setup(double fc, double fs) {
        const double rc = 1.0 / (2.0 * 3.14159265358979323846 * fc), t = 1.0 / fs;
        a_ = rc / (rc + t);
        reset();
    }
    void reset() {
        for (int k = 0; k < N; k++) x1_[k] = y1_[k] = 0.0;
    }
    // channel k's next sample
    double run(int k, double x) {
        double y = a_ * (y1_[k] + x - x1_[k]);
        if (std::fabs(y) < 1e-30) y = 0.0;   // a held DC decays toward denormals, slow on some CPUs
        x1_[k] = x, y1_[k] = y;
        return y;
    }
    double coefficient() const { return a_; }

private:
    double a_ = 1.0;
    double x1_[N] = {}, y1_[N] = {};
};

}  // namespace kit
