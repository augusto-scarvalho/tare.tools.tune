#pragma once
#include "speaker.hpp"

namespace tune {
struct Emotion {
    double pitch = 0, range = 1, rate = 1, tilt = 0, breath = 0, final = 0, jitter = 0, pause = 1;
};

inline Emotion emotion(std::string name) {
    for (char &c : name) if (c >= 'A' && c <= 'Z') c += 32;
    auto is = [&](std::initializer_list<std::string_view> names) { return std::find(names.begin(),names.end(),name) != names.end(); };
    if (is({"neutro","neutral","normal"})) return {};
    if (is({"alegria","feliz","alegre","happy","joy"})) return {6.3,1.27,.98,1.05,-.11,-1.4};
    if (is({"raiva","bravo","brava","irritado","angry","anger"})) return {4.6,1.27,1.05,1.1,0,-3.5};
    if (is({"tristeza","triste","sad","sadness"})) return {-.2,.97,.92,.25,.13,1.5,0,1.3};
    if (is({"medo","assustado","assustada","fear","scared"})) return {5,1.15,1.12,.4,.15,0,.35};
    if (is({"surpresa","surpreso","surprise","surprised"})) return {4,1.5,.97,.6};
    if (is({"sussurro","whisper","sussurrando"})) return {-1,.7,.9,0,1,0,0,1.2};
    throw std::invalid_argument("unknown emotion");
}

}  // namespace tune
