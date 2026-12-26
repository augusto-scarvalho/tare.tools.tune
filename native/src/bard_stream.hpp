#pragma once
#include "tare_stream.h"
#include "rng.hpp"

struct tt_bard {
    enum Mood { Merry, Ballad, Jig, Elegy, Victory };
    struct Settings {
        uint64_t seed;
        Mood mood = Merry;
        bool playing = true, vocalize = false;
        float bpm = 0, volume = .7f;
    } target;
    float rate;
    uint64_t rng;
    Mood mood = Merry;
    bool started = false, changing = false;
    float fade = 0, transition = 1, volume = .7f, vocal = 0;

    // Two bars per phrase. Each cell is an eighth note, hold or rest.
    static constexpr int hold = -1, rest = -2;
    int notes[64]{}, roots[8]{}, slot = -1;
    double clock = 1;
    float pitch[16]{};
    struct String {
        float line[3072]{};
        int size = 0, index = 0, age = 0;
        float fraction = 0, last = 0, previous = 0;
        float tick(float rate);
    } strings[4];
    int string_index = 0;
    float wood = 0, body = 0;
    // Short, unequal reflection paths for the shared acoustic space.
    float room_l[9216]{}, room_r[9216]{};
    int pos_l = 0, pos_r = 0, len_l, len_r;
    float flute_phase = 0, frequency = 0, goal = 0, vibrato = 0, envelope = 0;
    float age = 0, chiff = 0, tongue = 0, breath = 0, accent = 0;
    bool sustained = false;
    struct Formant {
        float a = 0, b = 0, drive = 0, y = 0, z = 0;
        void tune(float hz, float width, float rate);
        float filter(float x);
    } vowel[2];
    float hum_phase = 0, hum_gain = 0;
    float drum_phase = 0, drum = 0, drop = 0, rim = 0, tap = 0;
    float attack, release, slew, decay, bend, rim_decay, air, hum_slew;
    explicit tt_bard(uint64_t seed, int sr);
    void compose();
    void pluck(float hz, float gain);
    void beat();
    void render(float *out, int frames);
};
