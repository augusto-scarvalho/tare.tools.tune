#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace tune {
struct Bark {
    std::string name, kind, voice, performer;
    double tract, pitch;
    int start, frames;
    double duration() const { return .005 * frames; }
};
}  // namespace tune

// Keep the bank compact. Only the selected clip expands to doubles.
struct tt_barks {
    std::vector<tune::Bark> clips;
    std::vector<float> f0;
    std::vector<uint8_t> env, ap;
};
