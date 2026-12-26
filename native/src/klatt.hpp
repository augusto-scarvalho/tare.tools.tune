#pragma once
#include <cstdint>
#include <vector>

namespace tune {
struct Json;

struct SpeechFrame {
    double f0, av, ah, af, ab, ga, gb;
    double fnp, fnz, f[5], b[5], fa, wa, fb, wb;
};

struct SpeechProgram {
    std::vector<SpeechFrame> frames;
    double frame_rate = 400, tilt = 3000, jitter = .1, rough = 0, rate = 30, sub = 0, gain = 1;
    double duration() const { return frames.size() / frame_rate; }
};

SpeechProgram read_speech(const Json &j);
std::vector<double> render_speech(const SpeechProgram &p, int sr, uint64_t seed, bool normalize = true);
}  // namespace tune
