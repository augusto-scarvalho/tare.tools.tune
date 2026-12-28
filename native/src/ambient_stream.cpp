#include "ambient_stream.hpp"
#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace {
constexpr float tau = 6.28318530718f;
float random01(uint64_t &state) {
    return float(tune::fmix(state += tune::GOLDEN) >> 40) * 0x1p-24f;
}
float smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3 - 2 * x);
}
// [7/6] Pade tanh on [-3,3]. Keep generous headroom even at full master.
float limit(float x) {
    x = std::clamp(x, -3.f, 3.f);
    float s = x * x;
    return .89f * x * (135135 + s * (17325 + s * (378 + s))) /
           (135135 + s * (62370 + s * (3150 + 28 * s)));
}
float lp(float &y, float x, float k) {
    y += k * (x - y);
    return y;
}
}

tt_ambient::tt_ambient(uint64_t seed, int sr)
    : rate(float(sr)), dt(stride / rate), smoothing(-std::expm1(-dt / .05f)),
      rng(seed), bird_rng(tune::key(seed, "bird")) {
    auto pole = [sr](float hz) { return 1 - std::exp(-tau * hz / sr); };
    low = pole(220);
    mid = pole(1000);
    air = pole(2650);
    rain_lp = pole(3600);
    bass = pole(150);
    deep = pole(40);
    ember = pole(110);
    phase1 = random01(rng) * tau;
    phase2 = random01(rng) * tau;
    water_lfo_l = random01(rng) * tau;
    water_lfo_r = random01(rng) * tau;
    cricket[0].wait = .25f + .5f * random01(bird_rng);
    cricket[1].wait = .75f + .6f * random01(bird_rng);
    cricket[0].pan = -.38f;
    cricket[1].pan = .41f;
    cricket[0].pitch = 3820.f * tau / rate;
    cricket[1].pitch = 4190.f * tau / rate;
    gain[Cutoff] = pole(18000);
    gain[Output] = .7f;
}

void tt_ambient::Modes::start(int i, float hz, float decay, float gain, float pan, float rate) {
    float r = std::exp(-1 / (rate * decay)), w = tau * hz / rate;
    a[i] = 2 * r * std::cos(w);
    b[i] = -r * r;
    y[i] = 0;
    z[i] = -std::sin(w) * gain;
    left[i] = 1 - pan;
    right[i] = 1 + pan;
}

inline void tt_ambient::Modes::mix(float &l, float &r, const Levels &levels) {
    for (int i = 0; i < N; ++i) {
        float v = a[i] * y[i] + b[i] * z[i];
        z[i] = y[i];
        y[i] = v;
    }
    for (int i = 0; i < 4; ++i) {
        l += left[i] * y[i];
        r += right[i] * y[i];
    }
    const auto &p = levels.value;
    float mug = p[TavernClink] * (y[10] + .62f * y[11]);
    // Keep water bubble modes whisper-quiet (flow turbulence carries running water, never modem pings).
    l = l * p[Water] * .18f + p[Fire] * left[4] * y[4] + p[Room] * left[7] * y[7]
        + p[Lava] * left[9] * y[9] + left[10] * mug;
    r = r * p[Water] * .18f + p[Fire] * right[4] * y[4] + p[Room] * right[7] * y[7]
        + p[Lava] * right[9] * y[9] + right[10] * mug;
}

void tt_ambient::Anvil::strike(float f0, float accent, bool hot_iron, float pan, float rate, uint64_t &rng) {
    // Hardened-steel London-pattern anvil inharmonic partials + oak stump body resonance.
    // Hot iron on the face damps the high ring slightly while emphasizing weight and clang;
    // a resting tap on the bare horn/face rings brighter and longer.
    constexpr float ratios[M] = {0.43f, 1.00f, 1.84f, 2.76f, 4.11f};
    const float decays[M] = {
        hot_iron ? 0.085f : 0.115f,
        hot_iron ? 0.28f : 0.44f,
        hot_iron ? 0.21f : 0.34f,
        hot_iron ? 0.12f : 0.20f,
        hot_iron ? 0.045f : 0.085f
    };
    const float amps[M] = {
        (hot_iron ? 0.15f : 0.08f) * accent,
        (hot_iron ? 0.17f : 0.15f) * accent,
        (hot_iron ? 0.14f : 0.13f) * accent,
        (hot_iron ? 0.095f : 0.105f) * accent,
        (hot_iron ? 0.055f : 0.075f) * accent
    };
    for (int i = 0; i < M; ++i) {
        float jitter = 1.f + 0.012f * (random01(rng) - 0.5f);
        float hz = std::min(f0 * ratios[i] * jitter, rate * 0.42f);
        float r = std::exp(-1.f / (rate * decays[i]));
        float w = tau * hz / rate;
        a[i] = 2.f * r * std::cos(w);
        b[i] = -r * r;
        // Inject impulse cleanly into running resonator so consecutive strikes build naturally.
        z[i] -= std::sin(w) * amps[i];
    }
    // Oak stump + heavy anvil mass low-end thud (pitch drops 215 Hz -> 88 Hz).
    thud_phase = 0.f;
    thud_freq = (hot_iron ? 215.f : 250.f) * tau / rate;
    thud_end = 86.f * tau / rate;
    thud_amp = (hot_iron ? 0.24f : 0.10f) * accent;
    thud_decay = std::exp(-1.f / (rate * (hot_iron ? 0.032f : 0.020f)));
    // Hammer-against-steel broadband impact transient (~6 ms).
    impact_env = (hot_iron ? 0.36f : 0.20f) * accent;
    impact_decay = std::exp(-1.f / (rate * 0.0055f));
    pan_l = 1.f - pan;
    pan_r = 1.f + pan;
}

inline void tt_ambient::Anvil::render(float noise, float &out_l, float &out_r, float forge_lvl) {
    if (forge_lvl < 1e-4f) return;
    float ring = 0.f;
    for (int i = 0; i < M; ++i) {
        float v = a[i] * y[i] + b[i] * z[i];
        z[i] = y[i];
        y[i] = v;
        ring += v;
    }
    float thud = 0.f;
    if (thud_amp > 1e-5f) {
        thud = thud_amp * std::sin(thud_phase);
        thud_phase += thud_freq;
        if (thud_phase >= tau) thud_phase -= tau;
        thud_freq += (thud_end - thud_freq) * 0.0045f;
        thud_amp *= thud_decay;
    }
    float click = 0.f;
    if (impact_env > 1e-5f) {
        // Band-shaped steel-on-steel clack (~1.2 kHz - 4.5 kHz).
        impact_lp += 0.42f * (noise - impact_lp);
        impact_bp += 0.11f * (impact_lp - impact_bp);
        click = impact_env * (impact_lp - impact_bp);
        impact_env *= impact_decay;
    }
    // Gentle warm saturation glues steel modes + oak thud + impact transient into a heavy forge strike
    // without ducking or pumping the background hearth.
    float raw = (ring + thud + click) * 1.35f;
    float shaped = raw / (1.f + 0.45f * std::abs(raw));
    float s = forge_lvl * 0.44f * shaped;
    out_l += pan_l * s;
    out_r += pan_r * s;
}

void tt_ambient::spawn_drip(float f0, float sweep, float dur, float decay_tau, float amp, float pan, float lp_hz, bool add_splash) {
    Drip &d = drips[drip_cursor];
    drip_cursor = (drip_cursor + 1) % DRIPS;
    d.active = 1.f;
    d.age = 0.f;
    d.dur = dur;
    d.phase = 0.f;
    d.f_start = f0;
    d.f_sweep = sweep;
    d.chirp_tau = dur * 0.42f;
    d.decay_tau = decay_tau;
    d.amp = amp;
    d.splash = add_splash ? (amp * 0.22f) : 0.f;
    d.pan_l = 1.f - pan;
    d.pan_r = 1.f + pan;
    d.lp_state = 0.f;
    d.lp_k = 1.f - std::exp(-tau * std::clamp(lp_hz, 350.f, 6000.f) / rate);
}

void tt_ambient::step_crickets(float activity, float &cl, float &cr) {
    cl = cr = 0;
    if (activity < 1e-4f) {
        cricket[0].pulses = cricket[1].pulses = 0;
        return;
    }
    auto u = [&] { return random01(bird_rng); };
    for (int k = 0; k < 2; ++k) {
        auto &ck = cricket[k];
        ck.wait -= dt;
        if (ck.wait <= 0) {
            if (!ck.pulses) {
                ck.pulses = 3 + int(2 * u());
                ck.pitch = ((k == 0 ? 3780.f : 4160.f) + 140.f * u()) * tau / rate;
                ck.pan = (k == 0 ? -.45f : .45f) + .16f * (u() - .5f);
                ck.amp = .018f + .009f * u();
            }
            --ck.pulses;
            ck.age = 0;
            ck.dur = .024f + .008f * u();
            ck.wait = ck.pulses ? (.042f + .008f * u()) : (.55f + 1.15f * u());
        }
        if (ck.age < ck.dur) {
            float env = smooth(ck.age / .006f) * smooth((ck.dur - ck.age) / .008f);
            float a = ck.amp * activity * env;
            cl += a * (1 - ck.pan);
            cr += a * (1 + ck.pan);
            ck.age += dt;
        }
    }
}

void tt_ambient::next_call(float activity) {
    auto &c = call;
    auto u = [&] { return random01(bird_rng); };
    bool night = level.value[Time] >= .65f;
    if (activity == 0 || (c.owl != night && (c.elements || c.trill))) {
        if (c.elements || c.trill) c.wait = .5f;
        c.elements = c.trill = 0;
        return;
    }
    // Only the silence before a phrase stretches with population and danger.
    c.wait -= dt * (c.elements || c.trill ? 1.f : activity);
    if (c.wait > 0) return;
    if (!c.elements && !c.trill) {
        c.owl = night;
        c.base = night ? 345 + 18 * u() : 2680 + 1150 * u();
        c.elements = night ? 5 : 3 + int(5 * u());
        c.pan = u() * 1.1f - .55f;
    }
    float start, end;
    c.phase = c.age = 0;
    if (c.owl) {
        // ambience.py::owl, measured from the preceding onset.
        constexpr float lengths[] = {.08f, .11f, .27f, .35f, .27f};
        constexpr float spacing[] = {.32f, .15f, .62f, .58f};
        constexpr float ratio[] = {1, 1.06f, 1.06f, 1.05f, .98f};
        int i = 5 - c.elements--;
        c.duration = lengths[i];
        c.wait = i < 4 ? spacing[i] : 8 + 12 * u();
        start = c.base * ratio[i] * 1.01f;
        end = start * .94f;
        c.amp = i < 2 ? .049f : .063f;
    } else {
        float kind = c.trill ? 1.f : u();
        if (!c.trill) --c.elements;
        float f = c.base * (.88f + .24f * u());
        c.amp = .022f + .015f * u();
        if (kind < .38f) {
            c.duration = .08f + .17f * u();
            start = f;
            end = f * (.88f + .24f * u());
        } else if (kind < .79f) {
            c.duration = .022f + .038f * u();
            start = 2200 + 420 * u();
            end = 4100 + 700 * u();
            if (u() < .5f) std::swap(start, end);
        } else {
            if (!c.trill) {
                c.trill = 5 + int(6 * u());
                c.trill_pitch = f;
            }
            --c.trill;
            c.duration = .021f;
            start = c.trill_pitch * 1.17f;
            end = c.trill_pitch * .83f;
            c.amp *= c.trill % 2 ? .7f : .9f;
        }
        c.wait = c.trill ? .045f : c.duration + (c.elements ? .06f + .26f * u() : 1.25f + 2 * u());
        start = std::clamp(start, 2200.f, 4800.f);
        end = std::clamp(end, 2200.f, 4800.f);
    }
    c.pitch = start * tau / rate;
    c.glide = (end - start) * tau / (rate * rate * c.duration);
}

void tt_ambient::control() {
    auto &p = level.value;
    for (int i = 0; i < Count; ++i) {
        float delta = target.value[i] - p[i];
        p[i] = std::abs(delta) < 1e-5f ? target.value[i] : p[i] + smoothing * delta;
    }
    // Flush inaudible tails so silent biomes don't pay for subnormal arithmetic.
    for (auto &c : channel) {
        if (std::abs(c.soft) < 1e-20f) c.soft = 0;
        if (std::abs(c.out) < 1e-20f) c.out = 0;
    }
    auto u = [&] { return random01(rng); };
    auto ramp = [&](Gain i, float value) { step[i] = (value - gain[i]) / stride; };
    for (int i = 0; i < Modes::N; ++i) {
        if (std::abs(modes.y[i]) + std::abs(modes.z[i]) < 1e-12f)
            modes.y[i] = modes.z[i] = 0;
    }
    for (int i = 0; i < Anvil::M; ++i) {
        if (std::abs(anvil.y[i]) + std::abs(anvil.z[i]) < 1e-12f)
            anvil.y[i] = anvil.z[i] = 0;
    }
    phase1 += dt * tau * .137f;
    phase2 += dt * tau * .317f;
    water_lfo_l += dt * tau * .41f;
    water_lfo_r += dt * tau * .53f;
    if (phase1 >= tau) phase1 -= tau;
    if (phase2 >= tau) phase2 -= tau;
    if (water_lfo_l >= tau) water_lfo_l -= tau;
    if (water_lfo_r >= tau) water_lfo_r -= tau;
    float swell = .5f + .32f * std::sin(phase1) + .18f * std::sin(phase2);
    whistle_freq = 2 * std::sin(.5f * tau * (600 + 450 * swell) / rate);
    ramp(Body, p[Wind] * (.56f + (.25f + .68f * p[Gust]) * swell));
    ramp(Whistle, p[Gust] * (.013f + .073f * swell * swell));
    flutter *= std::exp(-dt * 33);
    if (u() < dt * (3 + 12 * swell)) flutter += .5f * u();
    ramp(Rustle, p[Leaves] * (.065f + .13f * swell + .14f * flutter));
    ramp(Flow, p[Water] * (.195f + .035f * std::sin(phase2)));
    ramp(Shower, p[Rain] * .138f);
    ramp(Hearth, p[Fire] * (.64f + .14f * std::sin(phase2 * 2.4f)));
    ramp(Wood, p[Room] * .26f);
    // Rare, subtle micro-bubbles only (3-9/sec) instead of 40-75/sec dial-up-like sine pings.
    water_rate = (3.f + 6.f * p[Water]) / rate;
    rain_rate = (180 + 650 * p[Rain]) / rate;
    fire_rate = (2 + 6 * p[Fire]) / rate;
    // Independent organic lap/ripple modulation on L/R water channels.
    for (int i = 0; i < 2; ++i) {
        channel[i].flow_env *= std::exp(-dt * 5.5f);
        if (p[Water] > 1e-4f && u() < dt * (2.2f + 3.5f * p[Water])) {
            channel[i].flow_env = std::min(1.f, channel[i].flow_env + .28f + .35f * u());
        }
    }

    rumble_time += dt;
    if (rumble_time > 5) rumble_time = -5 - 13 * u();
    float rumble = smooth(rumble_time * 1.8f) * smooth((5 - rumble_time) * .25f);
    ramp(Roll, p[Thunder] * rumble * (2.05f + .55f * std::sin(8 * rumble_time + phase2)
                                                     + .4f * std::sin(15 * rumble_time)));
    if ((clink_time += dt) >= 0) {
        modes.start(7, 1850 + 1100 * u(), .075f, .044f, .35f, rate);
        clink_time = -3 - 6 * u();
    }
    // Realistic blacksmith rhythm: hearth stays completely steady during hammering (never ducks or stops
    // on impacts). A gentle bellows puff only happens occasionally during the long reheat pause between
    // hammer batches, never synchronously between individual strikes.
    if (p[Forge] > 1e-4f) {
        forge_time += dt;
        if (forge_time >= 0) {
            if (!strikes) strikes = 3 + int(u() * 3); // 3 to 5 strikes per heat
            bool tap = (strikes == 1 && u() < 0.65f); // light resting tap on the bare anvil face
            float f0 = tap ? (960.f + 55.f * u()) : (760.f + 42.f * u());
            float accent = tap ? (0.46f + 0.12f * u()) : (0.86f + 0.24f * u());
            anvil.strike(f0, accent, !tap, -.30f + .08f * (u() - .5f), rate, rng);
            strike = tap ? .09f : .22f;
            --strikes;
            if (strikes > 0) {
                forge_time = -(tap ? .38f : (.58f + .18f * u()));
            } else {
                ++forge_batches;
                if (forge_batches >= 2 && u() < 0.55f) {
                    quench_time = 0.f;
                    forge_batches = 0;
                    forge_time = -2.9f - 2.2f * u();
                } else {
                    if (u() < 0.45f) bellows_time = 0.f;
                    forge_time = -2.6f - 2.6f * u();
                }
            }
        }
        float b = 0.f;
        if (bellows_time >= 0.f) {
            bellows_time += dt;
            if (bellows_time < 1.35f) {
                // Soft, low warm air swell while reheating iron in the coals (never during strikes).
                b = p[Forge] * 0.11f * smooth(bellows_time / 0.35f) * smooth((1.35f - bellows_time) / 0.55f);
            } else {
                bellows_time = -1.f;
            }
        }
        ramp(Breath, b);
        float q = 0.f;
        if (quench_time >= 0.f) {
            quench_time += dt;
            if (quench_time < 0.75f) {
                q = p[Forge] * 0.16f * smooth(quench_time / 0.05f) * smooth((0.75f - quench_time) / 0.50f);
            } else {
                quench_time = -1.f;
            }
        }
        ramp(QuenchG, q);
    } else {
        bellows_time = -1.f;
        quench_time = -1.f;
        ramp(Breath, 0.f);
        ramp(QuenchG, 0.f);
    }

    // Minnaert cave/sewer water drops: irregular organic drops with upward pitch chirp + early cave echoes.
    for (auto &ec : echoes) {
        if (ec.delay >= 0.f) {
            ec.delay -= dt;
            if (ec.delay <= 0.f) {
                ec.delay = -1.f;
                if (p[CaveDrip] > 1e-4f) {
                    spawn_drip(ec.f0, ec.sweep, ec.dur, ec.decay_tau, ec.amp * p[CaveDrip], ec.pan, ec.lp_hz, false);
                }
            }
        }
    }
    if (p[CaveDrip] > 1e-4f) {
        if ((drip_time += dt) >= 0) {
            float r = u();
            // Natural pool bubble range: 520..1580 Hz sweeping upward +50%..+95% over 14..32 ms.
            float f0 = 520.f + 1060.f * r * r;
            float sweep = 0.52f + 0.44f * u();
            float dur = 0.020f + 0.014f * (1.f - r);
            float decay_tau = 0.0085f + 0.0085f * (1.f - r);
            float pan = u() * 1.15f - .575f;
            float amp = (0.075f + 0.045f * u()) * p[CaveDrip];
            spawn_drip(f0, sweep, dur, decay_tau, amp, pan, 4200.f, true);
            // Queue two muffled stereo cave-wall reflections.
            auto &e1 = echoes[echo_cursor]; echo_cursor = (echo_cursor + 1) % 4;
            e1 = {0.055f + 0.035f * u(), f0 * 0.99f, sweep * 0.92f, dur * 1.1f, decay_tau * 1.15f, amp * 0.27f, -pan * 0.7f, 1850.f};
            auto &e2 = echoes[echo_cursor]; echo_cursor = (echo_cursor + 1) % 4;
            e2 = {0.135f + 0.055f * u(), f0 * 0.98f, sweep * 0.85f, dur * 1.2f, decay_tau * 1.25f, amp * 0.13f, pan * 0.25f, 1250.f};
            // Occasional quick double-drop from the same stalactite.
            drip_time = (u() < 0.22f) ? -(.22f + .18f * u()) : -(.95f + 2.45f * u());
        }
    }
    if ((lava_time += dt) >= 0) {
        if (p[Lava] > 1e-4f) {
            float pan = u() * .9f - .45f;
            float hz = 92.f + 85.f * u();
            modes.start(9, hz, .085f + .055f * u(), .095f + .045f * u(), pan, rate);
        }
        lava_time = -.45f - 1.25f * u();
    }
    if ((mug_time += dt) >= 0) {
        if (p[TavernClink] > 1e-4f) {
            float pan = u() * .9f - .45f;
            float hz = 1380.f + 420.f * u();
            modes.start(10, hz, .095f, .042f, pan, rate);
            modes.start(11, hz * 2.13f, .065f, .026f, pan, rate);
        }
        mug_time = -1.6f - 3.2f * u();
    }

    float calm = smooth((.55f - p[Danger]) / .30f);
    float activity = p[Birds] * calm;
    next_call(activity);
    float song = 0;
    if (call.age < call.duration) {
        float attack = std::min(call.duration / 3, call.owl ? .04f : .009f);
        float release = std::min(call.duration / 2, call.owl ? .10f : .022f);
        song = call.amp * activity * smooth(call.age / attack) * smooth((call.duration - call.age) / release);
        call.age += dt;
    }
    ramp(SongL, song * (1 - call.pan));
    ramp(SongR, song * (1 + call.pan));
    float cl = 0, cr = 0;
    step_crickets(p[Crickets] * calm, cl, cr);
    ramp(CricketL, cl);
    ramp(CricketR, cr);
    ramp(SteamG, p[Steam] * (.105f + .035f * std::sin(phase1 * .7f + phase2)));
    ramp(LavaG, p[Lava] * (.26f + .06f * std::sin(phase1 * 1.4f)));
    ramp(DreadG, p[Dread] * (.036f + .010f * std::sin(phase1 * .5f)));
    float hz = 18000 * std::exp(-2.5539f * p[Muffle]);
    ramp(Cutoff, 1 - std::exp(-tau * hz / rate));
    ramp(Output, p[Master]);
    remaining = stride;
}

void tt_ambient::render(float *out, int frames) {
    auto u = [&] { return random01(rng); };
    while (frames--) {
        if (!remaining) control();
        --remaining;
        for (int i = 0; i < Gains; ++i) gain[i] += step[i];

        // Subtle, ultra-short micro-bubbles for running water (decay 4-7 ms, never tonal modem pings).
        if (u() < water_rate) {
            float f = u(), pan = u() - .5f;
            float amp = .012f + .018f * u(), decay = .0038f + .0035f * u();
            modes.start(bubble, 380.f + 850.f * f * f, decay, amp, pan, rate);
            bubble = (bubble + 1) % 4;
        }
        if (u() < fire_rate) {
            crackle = .14f + .3f * u();
            float pan = u() - .5f, decay = .0005f + .0009f * u();
            modes.start(4, 1000 + 4000 * u(), decay, .047f, pan, rate);
        }
        if (u() < rain_rate) channel[u() < .5f].rain += (u() - .5f) * .86f;
        float l = 0, r = 0;
        modes.mix(l, r, level);
        float common = 2 * u() - 1;
        anvil.render(common, l, r, level.value[Forge]);
        // Render active Minnaert water-droplet voices (upward chirp + micro-splash).
        const float inv_sr = 1.f / rate;
        for (auto &d : drips) {
            if (d.active <= 0.f) continue;
            float t = d.age;
            if (t >= d.dur) { d.active = 0.f; continue; }
            float rise = 1.f - std::exp(-t / d.chirp_tau);
            float f_inst = d.f_start * (1.f + d.f_sweep * rise);
            d.phase += tau * f_inst * inv_sr;
            if (d.phase >= tau) d.phase -= tau;
            float env = smooth(t / 0.0018f) * std::exp(-t / d.decay_tau) * smooth((d.dur - t) / 0.003f);
            float sig = d.amp * env * std::sin(d.phase);
            if (d.splash > 1e-5f && t < 0.0055f) {
                sig += d.splash * smooth((0.0055f - t) / 0.0055f) * common;
            }
            d.lp_state += d.lp_k * (sig - d.lp_state);
            l += d.pan_l * d.lp_state;
            r += d.pan_r * d.lp_state;
            d.age += inv_sr;
        }
        if (crackle > 1e-6f) crackle *= 1 - .135f * low;
        if (strike > 1e-6f) strike *= 1 - .065f * low;
        float wind = lp(brown, common, low);
        float thunder = lp(roll, common, bass);
        thunder -= lp(sub, thunder, deep);
        whistle_low += whistle_freq * whistle_band;
        whistle_band += whistle_freq * (common - whistle_low - .23f * whistle_band);
        float center = gain[Body] * .73f * wind + gain[Whistle] * whistle_band + gain[Roll] * thunder;
        float bird = 0;
        if (gain[SongL] || gain[SongR]) {
            call.phase += call.pitch;
            if (call.phase >= tau) call.phase -= tau;
            call.pitch += call.glide;
            bird = std::sin(call.phase);
            if (call.owl) bird += .08f * channel[0].mid;
        }
        float ck_sig = 0;
        if (gain[CricketL] || gain[CricketR]) {
            cricket[0].phase += cricket[0].pitch;
            if (cricket[0].phase >= tau) cricket[0].phase -= tau;
            cricket[1].phase += cricket[1].pitch;
            if (cricket[1].phase >= tau) cricket[1].phase -= tau;
            ck_sig = .55f * std::sin(cricket[0].phase) + .45f * std::sin(cricket[1].phase);
        }
        float dread_sig = 0;
        if (gain[DreadG] > 1e-6f) {
            dread_p1 += 55.f * tau / rate;
            if (dread_p1 >= tau) dread_p1 -= tau;
            dread_p2 += 56.15f * tau / rate;
            if (dread_p2 >= tau) dread_p2 -= tau;
            dread_sig = .5f * (std::sin(dread_p1) + std::sin(dread_p2));
        }

        for (int i = 0; i < 2; ++i) {
            Channel &c = channel[i];
            float x = 2 * u() - 1, y = 2 * u() - 1;
            float body = lp(c.wind, x, low);
            float leaf = lp(c.mid, x, mid) - body;
            float air_band = lp(c.high, x, air) - c.mid;
            float stream = lp(c.wet, y, air);
            float bed = lp(c.fire, y, ember);
            // Natural turbulent stream/sewer flow: warm low body + gently rippling mid-band current,
            // modulated independently L/R (zero metallic/modem tonal artifacts).
            float w_low = lp(c.flow_lp, stream, low);
            float w_mid = lp(c.flow_hp, stream, mid) - w_low;
            float w_lfo = 0.80f + 0.20f * std::sin(i ? water_lfo_r : water_lfo_l) + 0.35f * c.flow_env;
            float water = (0.52f * w_low + 0.65f * w_mid) * w_lfo + 0.22f * (stream - lp(c.room, stream, mid));
            float rain = lp(c.rain, .5f * (x + y), rain_lp);
            float mix = center + (i ? r : l) + bird * gain[SongL + i]
                      + ck_sig * gain[CricketL + i] + dread_sig * gain[DreadG]
                      + gain[Body] * .43f * body + gain[Rustle] * (leaf + .37f * air_band)
                      + gain[Flow] * water + gain[Shower] * (rain + .48f * c.mid)
                      + gain[Hearth] * (bed + crackle * (stream - c.room))
                      + gain[SteamG] * (air_band + .45f * leaf)
                      + gain[QuenchG] * (air_band + .85f * leaf)
                      + gain[LavaG] * bed
                      + level.value[Forge] * strike * leaf + gain[Wood] * (body + .35f * c.room)
                      + gain[Breath] * (.65f * body + .35f * leaf) * (i ? .78f : 1.f);
            // Round overlapping impulses before the room filter. Bound the
            // remaining slew even for coincident close drops at full gain.
            float warm = lp(c.soft, mix, rain_lp);
            float sample = limit(gain[Output] * lp(c.out, warm, gain[Cutoff]));
            c.last += std::clamp(sample - c.last, -.077f, .077f);
            *out++ = c.last;
        }
    }
}

tt_ambient *tt_ambient_new(uint64_t seed, int32_t sr) {
    if (sr < 16000 || sr > 192000) return nullptr;
    return new (std::nothrow) tt_ambient(seed, sr);
}
void tt_ambient_free(tt_ambient *a) { delete a; }
void tt_ambient_reset(tt_ambient *a, uint64_t seed) {
    if (!a) return;
    auto settings = a->target;
    *a = tt_ambient(seed, int(a->rate));
    a->target = settings;
}
int32_t tt_ambient_set_params(tt_ambient *a, const char *text) {
    if (!a || !text) return 1;
    try {
        auto json = tune::Json::parse(text);
        if (json.kind != tune::Json::OBJ) return 1;
        constexpr const char *names[] = {"wind", "wind_gust", "foliage", "water", "rain", "thunder",
            "fire", "birds", "danger", "time_of_day", "crowd_bed", "forge", "interior_muffle", "master_gain",
            "crickets", "cave_drip", "steam", "lava", "tavern_clink", "dread"};
        static_assert(sizeof(names) / sizeof(*names) == tt_ambient::Count);
        auto settings = a->target;
        for (int i = 0; i < tt_ambient::Count; ++i) {
            if (auto v = json.get(names[i])) {
                if (v->kind != tune::Json::NUM || !std::isfinite(v->num)) return 1;
                settings.value[i] = float(std::clamp(v->num, 0., 1.));
            }
        }
        a->target = settings;
        return 0;
    } catch (const std::bad_alloc &) { return 2; }
      catch (...) { return 1; }
}
int32_t tt_ambient_render_block(tt_ambient *a, float *out, int32_t frames) {
    if (!a || !out || frames < 0) return 1;
    a->render(out, frames);
    return 0;
}
