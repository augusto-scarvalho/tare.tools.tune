#include "bard_stream.hpp"
#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace {
constexpr float tau = 6.28318530718f;
struct Style {
    const char *name;
    int tonic, scale[7], bpm, eighths, pulse;
    bool drums;
};
constexpr Style styles[] = {
    {"tavern_merry",  62, {0,2,3,5,7,9,10}, 112, 8, 2, true},
    {"road_ballad",   57, {0,2,3,5,7,8,10},  84, 6, 2, false},
    {"festival_jig",  67, {0,2,4,5,7,9,10}, 104, 6, 3, true},
    {"elegy",         52, {0,1,3,5,7,8,10},  62, 6, 2, false},
    {"victory_epic",  62, {0,2,4,5,7,9,10}, 100, 8, 2, true},
};
float noise(uint64_t &state) {
    return float(tune::fmix(state += tune::GOLDEN) >> 40) * 0x1p-23f - 1;
}
float approach(float current, float target, float step) {
    return current + std::clamp(target - current, -step, step);
}
// Fold to a quarter cycle before the ninth-order sine expansion.
float sine_wave(float phase) {
    float x = .25f * tau - std::abs(phase - .25f * tau);
    if (x < -.25f * tau) x = -.5f * tau - x;
    float s = x * x;
    return x * (1 + s * (-1.f/6 + s * (1.f/120 + s * (-1.f/5040 + s/362880))));
}
float osc(float &phase, float increment) {
    phase += increment;
    if (phase >= tau) phase -= tau;
    return sine_wave(phase);
}
float harmonic(float phase) {
    float twice = 2 * phase;
    return sine_wave(twice >= tau ? twice - tau : twice);
}
}

tt_bard::tt_bard(uint64_t seed, int sr) : target{seed}, rate(float(sr)), rng(seed) {
    auto pole = [sr](float time) { return std::exp(-1 / (time * sr)); };
    attack = 1 - pole(.015f);
    release = 1 - pole(.034f);
    slew = 1 - pole(.004f);
    decay = pole(.092f);
    bend = pole(.028f);
    rim_decay = pole(.009f);
    air = 1 - pole(.00009f);
    hum_slew = 1 - pole(.074f);
    len_l = int(.0313f * rate);
    len_r = int(.0467f * rate);
}

void tt_bard::compose() {
    mood = target.mood;
    const auto &style = styles[mood];
    rng = tune::key(target.seed, style.name);
    auto pick = [&](int n) { return int(tune::fmix(rng += tune::GOLDEN) % n); };
    for (int i = 0; i < 16; ++i) {
        int midi = style.tonic + style.scale[i % 7] + 12 * (i / 7);
        pitch[i] = 440 * std::exp2((midi - 69) / 12.f);
    }
    // A rises from the tonic to a third or fifth, then resolves by step.
    // B answers in the upper register and leaves the fifth hanging.
    int landing = pick(2) ? 2 : 4;
    int peak = pick(2) ? 4 : 7;
    int passing = pick(2) ? 1 : 2;
    int answer = 8 + pick(2);
    int turn = pick(2) ? 5 : 6;
    int off = pick(2) ? hold : 6;
    int h = hold, r = rest;
    int opening = pick(3) ? 0 : 2;
    int step = opening == 2 ? 3 : 1;
    int crest = landing == 4 ? 5 : 3;
    int descent = pick(2) ? 3 : 5;
    int reply = pick(2) ? 5 : 7;
    const int a[][16] = {
        {opening,h,step,2, peak,h,landing,h, descent,h,2,1, 0,h,h,r},
        {opening,h,h,step,landing,h, crest,h,1,0,h,r},
        {opening,step,2, peak,h,landing, 3,2,1,0,h,r},
        {opening,h,h,h,passing,h, crest,h,1,0,h,r},
        {0,h,h,landing, peak,h,4,h, descent,h,2,1, 0,h,r,r}
    };
    const int b[][16] = {
        {7,h,answer,h,7,turn,5,h, 6,h,5,off,4,h,r,r},
        {5,h,7,h,answer,h, 7,h,turn,4,h,r},
        {7,h,answer,7,turn,5, 6,5,turn,4,h,r},
        {reply,h,h,answer,h,h, turn,h,5,4,h,r},
        {7,h,7,answer,7,h,5,h, 6,h,5,h,4,h,h,r}
    };
    int width = style.eighths;
    int response = pick(2) ? 3 : 1;
    if ((mood == Merry || mood == Victory) && descent == 5) response = 3;
    if ((mood == Ballad || mood == Elegy) && crest == 5) response = 3;
    int bridge = pick(2) ? 3 : 5;
    for (int phrase = 0; phrase < 4; ++phrase) {
        int start = 2 * phrase * width;
        std::copy_n(phrase == 2 ? b[mood] : a[mood], 2 * width, notes + start);
        roots[2 * phrase] = phrase == 2 ? bridge : 0;
        roots[2 * phrase + 1] = phrase == 2 ? 4 : response;
    }
    // A short breath through the final turnaround.
    notes[8 * width - 2] = rest;
    slot = -1;
    clock = 1;
    for (auto &s : strings) s.size = 0;
    string_index = 0;
    if (started) {
        std::fill_n(room_l, len_l, 0.f);
        std::fill_n(room_r, len_r, 0.f);
    }
    pos_l = pos_r = 0;
    body = wood = flute_phase = frequency = goal = vibrato = envelope = 0;
    hum_phase = hum_gain = age = chiff = tongue = breath = accent = 0;
    drum_phase = drum = drop = rim = tap = 0;
    sustained = false;
    bool dark = mood == Elegy || mood == Ballad;
    vowel[0].tune(dark ? 380 : 730, 130, rate);
    vowel[1].tune(dark ? 870 : 1150, 180, rate);
}

void tt_bard::pluck(float hz, float gain) {
    String &s = strings[string_index];
    string_index = (string_index + 1) % 4;
    // Compensate half a sample of group delay in the feedback average.
    float period = rate / hz - .5f;
    s.size = int(period);
    s.fraction = period - s.size;
    s.index = s.age = 0;
    s.last = s.previous = 0;
    int position = int(period * .21f);
    // A displaced string plus softer finger noise. The circular comb
    // cancels DC and suppresses partials with a node at the plucking point.
    float x = 0, y = 0;
    for (int i = 0; i < s.size; ++i) {
        x += .28f * (noise(rng) - x);
        y += .28f * (x - y);
        s.line[i] = y;
    }
    float tail[672];
    std::copy_n(s.line + s.size - position, position, tail);
    for (int i = s.size - 1; i >= 0; --i) {
        float delayed = i < position ? tail[i] : s.line[i - position];
        float shape = i < position ? float(i) / position : float(s.size - i) / (s.size - position);
        s.line[i] = gain * (.68f * (shape - .5f) + .62f * (s.line[i] - delayed));
    }
}

inline float tt_bard::String::tick(float rate) {
    if (!size) return 0;
    float x = line[index];
    float damped = .493f * (last + x);
    line[index] = damped + fraction * (previous - damped);
    previous = damped;
    last = x;
    if (++index == size) index = 0;
    if (++age > rate * 3) size = 0;
    return x * std::min(1.f, age * (350.f / rate));
}

void tt_bard::beat() {
    const Style &style = styles[mood];
    slot = (slot + 1) % (8 * style.eighths);
    int bar = slot / style.eighths, time = slot % style.eighths;
    int note = notes[slot];
    if (note == rest) {
        accent = 0;
        sustained = false;
    } else if (note >= 0) {
        goal = pitch[note];
        if (envelope < .008f) frequency = goal;
        age = 0;
        accent = time == 0 ? 1.f : (time % style.pulse ? .72f : .88f);
        chiff = envelope < .15f ? 1.f : .65f;
        sustained = note >= (mood == Elegy ? 3 : 4) && notes[slot + 1] == hold;
    }
    bool down = time == 0;
    bool second = time == (style.eighths == 8 ? 4 : style.pulse);
    if (!down && !second) return;
    bool cadence = bar % 2 && bar != 5;
    int root = roots[bar];
    // Land the tonic under the closing melody. Leave space in the elegy.
    if (down || mood != Elegy || cadence) {
        int degree = down ? root : cadence ? 0 : root + 4;
        float gain = mood == Ballad || mood == Elegy ? .215f : .163f;
        pluck(.5f * pitch[degree], gain * (down ? 1.f : .71f));
    }
    if (style.drums && (down || !cadence || mood == Victory)) {
        drum_phase = 0;
        drum = down ? .094f : .058f;
        drop = 1;
        rim = .028f;
    }
}

void tt_bard::Formant::tune(float hz, float width, float rate) {
    float pole = std::exp(-.5f * tau * width / rate), w = tau * hz / rate;
    a = 2 * pole * std::cos(w);
    b = -pole * pole;
    drive = 2 * (1 - pole) * std::sin(w);
    y = z = 0;
}
inline float tt_bard::Formant::filter(float x) {
    float v = drive * x + a * y + b * z;
    z = y;
    return y = v;
}

void tt_bard::render(float *out, int frames) {
    if (!started) {
        compose();
        started = true;
    }
    const float rad = tau / rate;
    const float play_step = 1 / (.15f * rate), switch_step = 1 / (.022f * rate);
    while (frames--) {
        // Re-score only at zero gain, even if a second edit arrives mid-fade.
        transition = approach(transition, changing ? 0.f : 1.f, switch_step);
        if (changing && (transition == 0 || fade == 0)) {
            compose();
            changing = false;
        }
        fade = approach(fade, target.playing ? 1.f : 0.f, play_step);
        if (!fade) {
            *out++ = 0;
            *out++ = 0;
            continue;
        }
        volume += attack * (target.volume - volume);
        vocal = approach(vocal, target.vocalize ? 1.f : 0.f, play_step);
        const auto &style = styles[mood];
        if (clock >= 1) {
            clock -= 1;
            beat();
        }
        clock += (target.bpm ? target.bpm : style.bpm) * style.pulse / (60.0 * rate);

        float lute = 0;
        for (auto &s : strings) lute += s.tick(rate);
        body += air * (lute - body);
        wood += air * (body - wood);

        // Legato keeps phase through interval changes. Vibrato blooms only
        // after the onset, with a short, filtered puff of air at the lip.
        age += 1 / rate;
        frequency += slew * (goal - frequency);
        envelope += (accent ? attack : release) * (accent - envelope);
        float vib = osc(vibrato, 5.2f * rad) * std::clamp((age - .12f) * 5, 0.f, 1.f);
        float inc = rad * frequency * (1 + .004f * vib - .009f * chiff);
        float sine = osc(flute_phase, inc);
        float second = harmonic(flute_phase);
        float third = sine * (3 - 4 * sine * sine);
        breath += air * (noise(rng) - breath);
        chiff *= bend;
        tongue += slew * (chiff - tongue);
        float expression = .92f + .045f * vib + .08f * std::min(1.f, age * 3);
        float flute = envelope * (mood == Elegy ? .11f : .138f) *
            ((1 - .94f * tongue) * expression * (sine + .2f * second + .063f * third)
             + breath * (.115f + .46f * tongue));

        float hum = 0;
        if (vocal > 0) {
            hum_gain += hum_slew * ((sustained ? 1.f : 0.f) - hum_gain);
            float h = osc(hum_phase, inc * .499f);
            float source = h + .23f * harmonic(hum_phase) + .17f * h * (3 - 4 * h * h) + .071f * breath;
            hum = .103f * vocal * hum_gain * (source * .42f + vowel[0].filter(source)
                                                          + .65f * vowel[1].filter(source));
        }
        float hit = 0;
        if (drum > .000001f) {
            tap += air * (noise(rng) - tap);
            hit = drum * osc(drum_phase, (58 + 52 * drop) * rad) + tap * rim;
            drum *= decay;
            drop *= bend;
            rim *= rim_decay;
            if (rim < 1e-8f) rim = 0;
        }
        float l = wood + .81f * flute + hit + .69f * hum;
        float r = .68f * wood + flute + hit + hum;
        float echo_l = room_l[pos_l], echo_r = room_r[pos_r];
        room_l[pos_l] = l + .48f * echo_r;
        room_r[pos_r] = r + .48f * echo_l;
        if (++pos_l == len_l) pos_l = 0;
        if (++pos_r == len_r) pos_r = 0;
        float gain = fade * transition * volume;
        *out++ = std::clamp(gain * (l + .185f * echo_l), -.88f, .88f);
        *out++ = std::clamp(gain * (r + .185f * echo_r), -.88f, .88f);
    }
}

tt_bard *tt_bard_new(uint64_t seed, int32_t sr) {
    if (sr < 16000 || sr > 192000) return nullptr;
    return new (std::nothrow) tt_bard(seed, sr);
}
void tt_bard_free(tt_bard *b) { delete b; }
void tt_bard_reset(tt_bard *b, uint64_t seed) {
    if (!b) return;
    auto settings = b->target;
    settings.seed = seed;
    int rate = int(b->rate);
    b->~tt_bard();
    new (b) tt_bard(seed, rate);
    b->target = settings;
}
int32_t tt_bard_configure(tt_bard *b, const char *text) {
    if (!b || !text) return 1;
    try {
        auto j = tune::Json::parse(text);
        if (j.kind != tune::Json::OBJ) return 1;
        auto s = b->target;
        if (auto v = j.get("mood")) {
            int i = 0;
            while (i < 5 && v->str != styles[i].name) ++i;
            if (i == 5) return 1;
            s.mood = tt_bard::Mood(i);
        }
        if (auto v = j.get("seed")) {
            if (!v->integer || v->num < 0 || (v->num != 0 && !v->whole)) return 1;
            s.seed = v->whole;
        }
        if (auto v = j.get("tempo_bpm")) {
            if (v->kind != tune::Json::NUM || !std::isfinite(v->num)) return 1;
            s.bpm = v->num == 0 ? 0 : float(std::clamp(v->num, 55., 160.));
        }
        if (auto v = j.get("volume")) {
            if (v->kind != tune::Json::NUM || !std::isfinite(v->num)) return 1;
            s.volume = float(std::clamp(v->num, 0., 1.));
        }
        if (auto v = j.get("playing")) {
            if (v->kind != tune::Json::BOOL) return 1;
            s.playing = v->num != 0;
        }
        if (auto v = j.get("vocalize")) {
            if (v->kind != tune::Json::BOOL) return 1;
            s.vocalize = v->num != 0;
        }
        if (b->started && (b->target.seed != s.seed || b->target.mood != s.mood)) b->changing = true;
        b->target = s;
        return 0;
    } catch (const std::bad_alloc &) { return 2; }
      catch (...) { return 1; }
}
int32_t tt_bard_render_block(tt_bard *b, float *out, int32_t frames) {
    if (!b || !out || frames < 0) return 1;
    b->render(out, frames);
    return 0;
}
