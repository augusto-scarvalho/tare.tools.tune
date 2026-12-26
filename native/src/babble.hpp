#pragma once
#include "klatt.hpp"

namespace tune {
struct Speaker;
SpeechProgram plan_babble(const Json &params, Speaker speaker, uint64_t seed);
}  // namespace tune
