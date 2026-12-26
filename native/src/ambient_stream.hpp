#pragma once
#include "tare_stream.h"
#include "rng.hpp"

struct tt_ambient {
    enum Param { Wind, Gust, Leaves, Water, Rain, Thunder, Fire, Birds, Danger, Time,
                 Room, Forge, Muffle, Master, Count };
    struct Levels {
        float value[Count]{};
        Levels() { value[Master] = .7f; }
    } target, level;

    // Interpolate control-rate endpoints, independent of the caller's block size.
    static constexpr int stride = 32;
    enum Gain { Body, Whistle, Rustle, Flow, Shower, Roll, Hearth, Wood, Breath,
                SongL, SongR, Cutoff, Output, Gains };
    float gain[Gains]{}, step[Gains]{};
    int remaining = 0;
    float rate, dt, smoothing;
    uint64_t rng, bird_rng;
    float phase1 = 0, phase2 = 0, rumble_time = -2, forge_time = -1, clink_time = -3;
    int strikes = 0;
    float flutter = 0, crackle = 0, strike = 0, water_rate = 0, rain_rate = 0, fire_rate = 0;
    float low, mid, air, rain_lp, bass, deep, ember;
    float whistle_freq = 0, whistle_low = 0, whistle_band = 0;
    float brown = 0, sub = 0, roll = 0;
    struct Channel {
        float wind = 0, mid = 0, high = 0, wet = 0, rain = 0, fire = 0, room = 0, soft = 0, out = 0, last = 0;
    } channel[2];

    // Damped sinusoidal modes. Four independent bubbles, a pop, two anvil
    // partials and a ceramic ring. Storage and work are bounded at any density.
    struct Modes {
        float y[8]{}, z[8]{}, a[8]{}, b[8]{}, left[8]{}, right[8]{};
        void start(int slot, float hz, float decay, float gain, float pan, float rate);
        void mix(float &l, float &r, const Levels &levels);
    } modes;
    int bubble = 0;

    struct Call {
        bool owl = false;
        int elements = 0, trill = 0;
        float wait = .65f, base = 0, pan = 0, age = 0, duration = 0, amp = 0;
        float phase = 0, pitch = 0, glide = 0, trill_pitch = 0;
    } call;
    explicit tt_ambient(uint64_t seed, int sr);
    void next_call(float activity);
    void control();
    void render(float *out, int frames);
};
