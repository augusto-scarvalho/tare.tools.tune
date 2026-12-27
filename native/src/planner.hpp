#pragma once
#include "bank.hpp"
#include "speaker.hpp"
#include "tare_tune.h"

namespace tune {
inline constexpr double VOICE_PEAK = .8912509381337456; // -1 dBFS
// Both backends use the bank's 5 ms clock. Syllable IDs survive accent expansions.
struct Target {
    std::string sym;
    bool stress = false;
    int flags = 0, syllable = -1, frames = 0;
    double seconds = 0;
};
struct Phrase {
    std::string kind;
    bool wh;
    std::vector<Target> phones;
};
struct Track {
    std::vector<Target> phones;
    std::vector<double> f0;
};
struct SpokenPlan {
    std::vector<double> pieces, f0;
    std::vector<int32_t> joins;
    double warp, breath, tilt, rough, sub, gap = 0;
    uint64_t seed;
};

bool nucleus(const std::string &sym);
double bank_natural_pitch(const tt_bank *bank);
void pitch_wander(std::vector<double> &f0, double semitones, uint64_t seed);
std::vector<Phrase> transcribe(const std::string &text, const std::string &lang, bool accent);
SpokenPlan select_units(const tt_bank &bank, Track track, const Speaker &s, uint64_t seed, bool singing);
std::vector<double> perform(const tt_bank &bank, const SpokenPlan &p, int sr);
std::vector<SpokenPlan> plan_natural(const tt_bank &bank, const Json &params, Speaker speaker, uint64_t seed);
} // namespace tune
