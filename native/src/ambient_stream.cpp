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
    for (int i = 0; i < 8; ++i) {
        float v = a[i] * y[i] + b[i] * z[i];
        z[i] = y[i];
        y[i] = v;
    }
    for (int i = 0; i < 4; ++i) {
        l += left[i] * y[i];
        r += right[i] * y[i];
    }
    const auto &p = levels.value;
    float metal = p[Forge] * (y[5] + y[6]);
    l = l * p[Water] + p[Fire] * left[4] * y[4] + left[5] * metal + p[Room] * left[7] * y[7];
    r = r * p[Water] + p[Fire] * right[4] * y[4] + right[5] * metal + p[Room] * right[7] * y[7];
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
    for (int i = 0; i < 8; ++i) {
        if (std::abs(modes.y[i]) + std::abs(modes.z[i]) < 1e-12f)
            modes.y[i] = modes.z[i] = 0;
    }
    phase1 += dt * tau * .137f;
    phase2 += dt * tau * .317f;
    if (phase1 >= tau) phase1 -= tau;
    if (phase2 >= tau) phase2 -= tau;
    float swell = .5f + .32f * std::sin(phase1) + .18f * std::sin(phase2);
    whistle_freq = 2 * std::sin(.5f * tau * (600 + 450 * swell) / rate);
    ramp(Body, p[Wind] * (.56f + (.25f + .68f * p[Gust]) * swell));
    ramp(Whistle, p[Gust] * (.013f + .073f * swell * swell));
    flutter *= std::exp(-dt * 33);
    if (u() < dt * (3 + 12 * swell)) flutter += .5f * u();
    ramp(Rustle, p[Leaves] * (.065f + .13f * swell + .14f * flutter));
    ramp(Flow, p[Water] * (.144f + .025f * std::sin(phase2)));
    ramp(Shower, p[Rain] * .138f);
    ramp(Hearth, p[Fire] * (.68f + .17f * std::sin(phase2 * 3)));
    ramp(Wood, p[Room] * .26f);
    water_rate = (20 + 55 * p[Water]) / rate;
    rain_rate = (180 + 650 * p[Rain]) / rate;
    fire_rate = (2 + 6 * p[Fire]) / rate;

    rumble_time += dt;
    if (rumble_time > 5) rumble_time = -5 - 13 * u();
    float rumble = smooth(rumble_time * 1.8f) * smooth((5 - rumble_time) * .25f);
    ramp(Roll, p[Thunder] * rumble * (2.05f + .55f * std::sin(8 * rumble_time + phase2)
                                                     + .4f * std::sin(15 * rumble_time)));
    if ((clink_time += dt) >= 0) {
        modes.start(7, 1850 + 1100 * u(), .075f, .044f, .35f, rate);
        clink_time = -3 - 6 * u();
    }
    forge_time += dt;
    ramp(Breath, p[Forge] * .25f * smooth(3 * (forge_time + .92f)) * smooth(-2 * forge_time));
    if (forge_time >= 0) {
        strike = .28f;
        float hz = 710 + 24 * u();
        modes.start(5, hz, .094f, .082f, -.32f, rate);
        modes.start(6, hz * 2.63f, .19f, .062f, -.32f, rate);
        if (!strikes) strikes = 2 + int(u() * 3);
        forge_time = --strikes ? -.85f - .1f * u() : -4 - 4 * u();
    }

    float activity = p[Birds] * smooth((.55f - p[Danger]) / .30f);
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

        // Bernoulli trials at audio rate approximate independent Poisson arrivals.
        if (u() < water_rate) {
            float f = u(), pan = u() - .5f;
            float amp = .021f + .034f * u(), decay = .009f + .013f * u();
            modes.start(bubble, 450 + 1950 * f * f, decay, amp, pan, rate);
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
        if (crackle > 1e-6f) crackle *= 1 - .135f * low;
        if (strike > 1e-6f) strike *= 1 - .065f * low;
        float common = 2 * u() - 1;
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

        for (int i = 0; i < 2; ++i) {
            Channel &c = channel[i];
            float x = 2 * u() - 1, y = 2 * u() - 1;
            float body = lp(c.wind, x, low);
            float leaf = lp(c.mid, x, mid) - body;
            float air_band = lp(c.high, x, air) - c.mid;
            float stream = lp(c.wet, y, air);
            float bed = lp(c.fire, y, ember);
            float water = stream - lp(c.room, stream, mid);
            float rain = lp(c.rain, .5f * (x + y), rain_lp);
            float mix = center + (i ? r : l) + bird * gain[SongL + i]
                      + gain[Body] * .43f * body + gain[Rustle] * (leaf + .37f * air_band)
                      + gain[Flow] * (water + .42f * c.room) + gain[Shower] * (rain + .48f * c.mid)
                      + gain[Hearth] * (bed + crackle * (stream - c.room))
                      + level.value[Forge] * strike * leaf + gain[Wood] * (body + .35f * c.room)
                      + gain[Breath] * (leaf + .5f * body) * (i ? .73f : 1.f);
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
            "fire", "birds", "danger", "time_of_day", "crowd_bed", "forge", "interior_muffle", "master_gain"};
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
