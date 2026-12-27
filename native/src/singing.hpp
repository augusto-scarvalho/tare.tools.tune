#pragma once
#include "planner.hpp"
#include "klatt.hpp"

namespace tune {
Track song_track(const Json &params, const Speaker &speaker, uint64_t seed);
SpeechProgram song_formants(const Track &track, const Speaker &speaker);
} // namespace tune
