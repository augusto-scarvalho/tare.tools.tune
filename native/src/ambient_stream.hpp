#pragma once
#include "tare_stream.h"
#include "rng.hpp"

struct tt_ambient {
    enum Param { Wind, Gust, Leaves, Water, Rain, Thunder, Fire, Birds, Danger, Time,
                 Room, Forge, Muffle, Master,
                 Crickets, CaveDrip, Steam, Lava, TavernClink, Dread, Count };
    struct Levels {
        float value[Count]{};
        Levels() { value[Master] = .7f; }
    } target, level;

    // Interpolate control-rate endpoints, independent of the caller's block size.
    static constexpr int stride = 32;
    enum Gain { Body, Whistle, Rustle, Flow, Shower, Roll, Hearth, Wood, Breath,
                SongL, SongR, Cutoff, Output,
                CricketL, CricketR, SteamG, LavaG, DreadG, QuenchG, Gains };
    float gain[Gains]{}, step[Gains]{};
    int remaining = 0;
    float rate, dt, smoothing;
    uint64_t rng, bird_rng;
    float phase1 = 0, phase2 = 0, rumble_time = -2, forge_time = -1, clink_time = -3;
    float drip_time = -.8f, lava_time = -.8f, mug_time = -2.2f;
    float quench_time = -1.f, bellows_time = -1.f;
    float dread_p1 = 0, dread_p2 = 0;
    float water_lfo_l = 0, water_lfo_r = 0;
    int strikes = 0, forge_batches = 0;
    float flutter = 0, crackle = 0, strike = 0, water_rate = 0, rain_rate = 0, fire_rate = 0;
    float low, mid, air, rain_lp, bass, deep, ember;
    float whistle_freq = 0, whistle_low = 0, whistle_band = 0;
    float brown = 0, sub = 0, roll = 0;
    struct Channel {
        float wind = 0, mid = 0, high = 0, wet = 0, rain = 0, fire = 0, room = 0, soft = 0, out = 0, last = 0;
        float flow_lp = 0, flow_hp = 0, flow_env = 0;
    } channel[2];

    // Damped sinusoidal modes: 0..3 water bubbles, 4 fire pop, 5..6 unused/reserved, 7 crowd clink,
    // 8 reserved, 9 lava bubble, 10..11 tavern pewter/glass clink.
    struct Modes {
        static constexpr int N = 12;
        float y[N]{}, z[N]{}, a[N]{}, b[N]{}, left[N]{}, right[N]{};
        void start(int slot, float hz, float decay, float gain, float pan, float rate);
        void mix(float &l, float &r, const Levels &levels);
    } modes;
    int bubble = 0;

    // Dedicated physical fantasy-anvil model: wooden stump thud (pitch-drop),
    // hammer-steel broadband transient, and 5 inharmonic hardened-steel modes + soft saturation.
    struct Anvil {
        static constexpr int M = 5;
        float y[M]{}, z[M]{}, a[M]{}, b[M]{};
        float thud_phase = 0, thud_freq = 0, thud_end = 0, thud_amp = 0, thud_decay = 0;
        float impact_env = 0, impact_decay = 0, impact_bp = 0, impact_lp = 0;
        float pan_l = 1.f, pan_r = 1.f;
        void strike(float f0, float accent, bool hot_iron, float pan, float rate, uint64_t &rng);
        void render(float noise, float &out_l, float &out_r, float forge_lvl);
    } anvil;

    // Dedicated Minnaert water-droplet voices (upward exponential pitch chirp + micro-splash
    // + delayed cave-wall early reflections) for organic cave/sewer drips.
    struct Drip {
        float active = 0, age = 0, dur = 0;
        float phase = 0, f_start = 0, f_sweep = 0, chirp_tau = 0, decay_tau = 0;
        float amp = 0, splash = 0, pan_l = 1.f, pan_r = 1.f, lp_state = 0, lp_k = 1.f;
    };
    static constexpr int DRIPS = 6; // 2 primary drops + 4 delayed cave reflections
    struct PendingEcho {
        float delay = -1.f, f0 = 0, sweep = 0, dur = 0, decay_tau = 0, amp = 0, pan = 0, lp_hz = 2000.f;
    };
    Drip drips[DRIPS]{};
    PendingEcho echoes[4]{};
    int drip_cursor = 0, echo_cursor = 0;
    void spawn_drip(float f0, float sweep, float dur, float decay_tau, float amp, float pan, float lp_hz, bool add_splash);

    struct Cricket {
        int pulses = 0;
        float wait = .35f, age = 0, dur = .028f, phase = 0, pitch = 0, pan = 0, amp = 0;
    } cricket[2];

    struct Call {
        bool owl = false;
        int elements = 0, trill = 0;
        float wait = .65f, base = 0, pan = 0, age = 0, duration = 0, amp = 0;
        float phase = 0, pitch = 0, glide = 0, trill_pitch = 0;
    } call;
    explicit tt_ambient(uint64_t seed, int sr);
    void next_call(float activity);
    void step_crickets(float activity, float &cl, float &cr);
    void control();
    void render(float *out, int frames);
};
