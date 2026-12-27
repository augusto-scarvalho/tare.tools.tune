#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace tune { struct PlanIndex; }

struct tt_bank {
    int32_t bands = 0;
    std::vector<double> f0;    // Hz
    std::vector<uint8_t> env;  // frames x bands, 0.5 dB steps above ENV_FLOOR
    std::vector<float> ap;     // frames x 5: float32 / 255, as the Python bank keeps it
    std::shared_ptr<const tune::PlanIndex> plan;
    std::size_t frames() const { return f0.size(); }
};
