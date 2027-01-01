// The compact text frontend retains rhythm and stress without a pronunciation dictionary.
#include "babble.hpp"
#include "speaker.hpp"
#include "rng.hpp"
#include "tare_tune.h"
#include "emotion.hpp"
#include "articulation.hpp"
#include <cmath>

namespace tune {
namespace {
using namespace articulation;

struct Syllable {
    Phone onset, vowel, coda;
    bool stress;
    double start = 0, end = 0;
};
struct Phrase {
    std::vector<Syllable> syllables;
    char mark = '.';
};

std::vector<Phrase> phrases(Str text, bool english, bool mumble, uint64_t seed) {
    std::vector<Phrase> result;
    Phrase phrase;
    std::string word;
    int count = 0, accent = -1;
    bool prev_vowel = false;
    auto end_word = [&] {
        if (word.empty()) return;
        if (english && count > 1 && word.back() == 'e' && word.substr(word.size()-2) != "le") --count;
        count = std::max(1,count);
        if (accent < 0) accent = english ? 0 : std::max(0,count-2);
        for (int i=0; i<count; ++i) {
            const auto base = key(seed,"gib",word,i);
            auto pick = [&](const char *part, int n) { return int(uniform(fold(base,part))*n); };
            int c = pick("c",19);
            if (english) {
                if (c == 9) c = 19;
                else if (c >= 15 && c <= 17) c += 5;
            }
            Syllable syl{consonants[c], english ? en[pick("v",10)] : pt[pick("v",11)], {}, i == accent};
            if (mumble) {
                syl.onset = consonants[6];
                syl.vowel = schwa;
            } else if (i+1 == count && uniform(fold(base,"coda")) < .25) {
                constexpr int codas[] = {7,10,8,2,4};
                int index = pick("k",english ? 5 : 4);
                syl.coda = consonants[!english && index == 3 ? 9 : codas[index]];
                if (english && index == 2) syl.coda = {60,450,900,2600,.8,0,'l'};
            }
            phrase.syllables.push_back(syl);
        }
        word.clear();
        count = 0;
        accent = -1;
        prev_vowel = false;
    };
    auto end_phrase = [&](char mark) {
        end_word();
        if (phrase.syllables.empty()) {
            if (!result.empty() && mark == '!' && result.back().mark == '?') result.back().mark = '*';
            return;
        }
        phrase.mark = mark;
        result.push_back(std::move(phrase));
        phrase = {};
    };
    for (size_t i=0; i<text.size(); ++i) {
        unsigned char c = text[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        bool stressed = false;
        if (c == 0xc3 && i+1 < text.size()) { // Latin-1 vowels in UTF-8
            unsigned char d = text[++i] | 32;
            if (d == 0xa7) c = 'c';
            else if (d >= 0xa0 && d <= 0xbc) {
                c = "aaaaaaaceeeeiiiidnoooooxouuuu"[d-0xa0];
                stressed = d != 0xbc;
            }
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            bool vowel = Str(english ? "aeiouy" : "aeiou").find(c) != Str::npos;
            if (vowel && (!prev_vowel || stressed)) ++count;
            if (vowel && stressed) accent = count-1;
            prev_vowel = vowel;
            word += char(c);
        } else if (text.substr(i,3) == "\xe2\x80\xa6" || text.substr(i,3) == "...") {
            end_phrase('~');
            i += 2;
        } else if (Str("?!.,").find(c) != Str::npos) end_phrase(char(c));
        else if (c != '\'') end_word();
    }
    end_phrase('.');
    require(!result.empty(),"nothing to say");
    return result;
}

void intonation(const Phrase &phrase, const Speaker &s, bool english, double final, Contour &pitch,
                bool animalese, uint64_t seed, int &note) {
    const auto &sy = phrase.syllables;
    size_t nuclear = sy.size()-1;
    while (nuclear && !sy[nuclear].stress) --nuclear;
    const double begin = sy.front().start, end = sy.back().end;
    const double r = s.range*(phrase.mark == '*' ? 1.6 : 1.);
    double target = s.pitch, nuclear_end = s.pitch;
    for (size_t i = 0; i < sy.size(); ++i) {
        auto &v = sy[i];
        const double base = s.pitch*(1.08-.18*(v.start-begin)/(end-begin));
        double a = base, b = base;
        if (i < nuclear) {
            if (v.stress) { a *= 1+.08*r; b *= 1+.22*r; }
        } else if (i == nuclear) {
            double tail;
            switch (phrase.mark) {
                case '!': a *= 1+.42*r; b *= 1+.05*r; tail = 1-.2*r; break;
                case '.': a *= 1+.24*r; b *= 1-.04*r; tail = 1-.24*r; break;
                case '?': case '*':
                    a *= 1+(english ? -.05 : .1)*r;
                    b = english ? base*(1+.25*r) : s.pitch*(1+.5*r);
                    tail = 1+(english ? .55 : .2)*r;
                    break;
                default: a *= 1+.12*r; b *= 1+.1*r; tail = 1+.15*r;
            }
            if (phrase.mark == '.' || phrase.mark == '!') {
                double shift = std::exp2(final/12);
                b *= shift;
                tail *= shift;
            }
            target = s.pitch*tail;
            nuclear_end = b;
        } else {
            double w = (v.end-sy[nuclear].end)/(end-sy[nuclear].end);
            a = b = nuclear_end + w*(target-nuclear_end);
        }
        double factor = animalese ? std::exp2(5*(2*uniform(key(seed,"note",note++))-1)/12) : 1.;
        pitch.emplace_back(v.start,a*factor);
        pitch.emplace_back(v.end,b*factor);
    }
}

struct BabbleCommon {
    bool english;
    std::string text;
    Emotion emo;
    double intensity;
};

BabbleCommon parse_babble_common(const Json &params) {
    const auto lang = label(params, "lang", "pt");
    const bool english = (lang == "en");
    require(english || lang == "pt", "unknown language");
    const auto text = label(params, "text");
    require(text.size() <= 4096, "text too long");
    const auto emo = emotion(label(params, "emotion", "neutro"));
    const double intensity = number(params, "intensity", .8, 0, 1);
    return {english, text, emo, intensity};
}

}  // namespace

SpeechProgram plan_babble(const Json &params, Speaker s, uint64_t seed) {
    const auto lang = label(params,"lang","pt"), style = label(params,"style","gibberish");
    const bool english = lang == "en", animalese = style == "animalese", mumble = style == "mumble";
    require(english || lang == "pt","unknown language");
    require(animalese || mumble || style == "gibberish","unknown babble style");
    const auto common = parse_babble_common(params);
    const auto &text = common.text;
    const auto &e = common.emo;
    const double k = common.intensity;
    s.pitch = std::round(s.pitch*std::exp2(e.pitch*k/12)*100)/100;
    s.range *= 1+(e.range-1)*k;
    s.rate *= 1+(e.rate-1)*k;
    s.breath += e.breath*k/1.5;
    if (e.breath*k >= 1) s.whisper = 1;
    if (animalese) { s.pitch *= 1.5; s.range *= .5; s.rate *= 2.2; }
    SpeechProgram p;
    p.tilt = std::round(s.tilt*std::exp2(e.tilt*k/3)*10)/10;
    p.jitter = s.jitter+e.jitter*k;
    p.rough = s.rough;
    p.rate = 32;
    p.sub = s.sub;

    Timeline line;
    line.add({0,500,1500,2500,0},30);
    Contour pitch{{0,s.pitch}};
    auto parts = phrases(text,english,mumble,seed);
    int note = 0;
    for (auto &phrase : parts) {
        auto &sy = phrase.syllables;
        for (size_t i=0; i<sy.size(); ++i) {
            auto &v = sy[i];
            bool last = i+1 == sy.size();
            line.consonant(v.onset,v.vowel,1/s.rate,english,v.stress,i==0);
            v.start = line.ms;
            double duration = v.vowel.ms*(v.stress ? 1.35 : (english && v.vowel.ms == 55 ? 1. : .8));
            line.add(v.vowel,duration*(last ? 1.45 : 1)/s.rate);
            v.end = line.ms;
            line.consonant(v.coda,last ? v.vowel : sy[i+1].vowel,(last ? 1.2 : 1)/s.rate,english,false,false);
        }
        intonation(phrase,s,english,e.final*k,pitch,animalese,seed,note);
        double pause = phrase.mark == ',' ? 80 : phrase.mark == '~' ? 600 : phrase.mark == '*' ? 420 : 380;
        if (&phrase == &parts.back() && phrase.mark != '~') line.pause(80);
        else line.pause(pause*(1+(e.pause-1)*k)/s.rate);
    }
    make_frames(p,line,pitch,s);
    return p;
}

namespace {
constexpr double RETRO_TAU = 6.283185307179586;

// Musical pentatonic/Dorian pitch steps (semitones) so retro character voices always sound
// pleasant and cohesive rather than dissonant or harsh.
constexpr int RETRO_SCALE[7] = {0, 2, 4, 7, 9, 12, 14};
constexpr int RETRO_MINOR[7] = {0, 2, 3, 5, 7, 10, 12};

struct RetroBiquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set_lowpass(double fc, double q, double sr) {
        double f = std::clamp(fc, 60.0, 0.42 * sr);
        double w = RETRO_TAU * f / sr;
        double cw = std::cos(w), sw = std::sin(w), a = sw / (2.0 * std::max(0.4, q));
        double a0 = 1.0 + a;
        b0 = ((1.0 - cw) * 0.5) / a0;
        b1 = (1.0 - cw) / a0;
        b2 = b0;
        a1 = (-2.0 * cw) / a0;
        a2 = (1.0 - a) / a0;
    }
    void set_bandpass(double fc, double q, double sr) {
        double f = std::clamp(fc, 80.0, 0.42 * sr);
        double w = RETRO_TAU * f / sr;
        double cw = std::cos(w), sw = std::sin(w), a = sw / (2.0 * std::max(0.5, q));
        double a0 = 1.0 + a;
        b0 = (a * q) / a0;
        b1 = 0.0;
        b2 = -b0;
        a1 = (-2.0 * cw) / a0;
        a2 = (1.0 - a) / a0;
    }
    double tick(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

std::vector<double> render_retro_babble(const tune::Json &params, tune::Speaker s, uint64_t seed, int sr,
                                        const std::string &style) {
    using namespace tune;
    const auto common = parse_babble_common(params);
    const bool english = common.english;
    const auto &text = common.text;
    const auto &e = common.emo;
    const double k = common.intensity;

    auto parts = phrases(text, english, false, seed);
    // Count total syllables and cap cleanly so long lines stay snappy & charming in gameplay.
    int max_syls = (style == "animalese_retro") ? 18 : 14;

    // Map speaker pitch cleanly into a pleasant musical instrument register per style.
    double base_hz = std::clamp(s.pitch, 75.0, 280.0);
    if (style == "retro_jrpg") base_hz *= 2.05;
    else if (style == "celeste") base_hz *= 1.85;
    else if (style == "banjo") base_hz *= 1.45;
    else base_hz *= 2.65; // animalese_retro
    double emo_st = std::clamp(e.pitch * k * 0.45, -3.0, 3.0);
    base_hz = std::clamp(base_hz * std::exp2(emo_st / 12.0), 110.0, 760.0);

    const bool minor = (e.pitch < 0.0 || e.final < -2.0 || s.rough > 0.25);
    const int *scale = minor ? RETRO_MINOR : RETRO_SCALE;
    const double rate = std::clamp(s.rate * (1.0 + (e.rate - 1.0) * k * 0.6), 0.75, 1.45);
    const bool metal = (s.crush >= 0.2);

    std::vector<double> out;
    out.reserve(size_t(sr * 2.5));
    // Short 15 ms lead-in
    out.insert(out.end(), size_t(0.015 * sr), 0.0);

    int emitted = 0;
    int idx = 0;
    for (size_t pi = 0; pi < parts.size() && emitted < max_syls; ++pi) {
        const auto &ph = parts[pi];
        const auto &sy = ph.syllables;
        const size_t n_sy = std::min<size_t>(sy.size(), size_t(max_syls - emitted));
        for (size_t si = 0; si < n_sy; ++si) {
            const bool is_last = (si + 1 == n_sy);
            const bool stressed = sy[si].stress;
            const uint64_t sk = key(seed, "retro", uint64_t(idx++));
            const double u0 = uniform(key(sk, "a"));
            const double u1 = uniform(key(sk, "b"));
            const double u2 = uniform(key(sk, "c"));

            // Musical note choice: small stepwise movement around character center, clear punctuation tail.
            int deg = 1 + int(u0 * 4.0);
            if (stressed) deg = std::min(5, deg + 1);
            if (is_last) {
                if (ph.mark == '?' || ph.mark == '*') deg = 5;
                else if (ph.mark == '!') deg = 4;
                else if (ph.mark == '.') deg = 0;
            }
            double note_hz = base_hz * std::exp2(double(scale[deg % 7]) / 12.0);
            double detune = (u1 - 0.5) * 0.35 * s.range;
            note_hz *= std::exp2(detune / 12.0);

            double dur_s = 0.072;
            double gap_s = 0.028;
            if (style == "retro_jrpg") {
                dur_s = (stressed ? 0.074 : 0.058) / rate;
                gap_s = (is_last ? 0.04 : 0.022) / rate;
            } else if (style == "celeste") {
                dur_s = (stressed ? 0.095 : 0.072) / rate;
                gap_s = (is_last ? 0.045 : 0.024) / rate;
            } else if (style == "banjo") {
                dur_s = (stressed ? 0.105 : 0.082) / rate;
                gap_s = (is_last ? 0.04 : 0.028) / rate;
            } else { // animalese_retro
                dur_s = (stressed ? 0.062 : 0.048) / rate;
                gap_s = (is_last ? 0.032 : 0.014) / rate;
            }
            if (is_last && (ph.mark == '?' || ph.mark == '!')) dur_s *= 1.25;

            const size_t n_samp = std::max<size_t>(size_t(0.02 * sr), size_t(dur_s * sr));
            const size_t n_gap = size_t(gap_s * sr);

            // Pitch bend curve per syllable
            double bend_st = 0.0;
            if (style == "banjo") bend_st = (u2 < 0.5 ? 2.6 : -2.2) * (stressed ? 1.2 : 0.85);
            else if (style == "celeste") bend_st = (is_last && ph.mark == '?') ? 3.2 : (is_last && ph.mark == '.') ? -2.0 : (u2 - 0.5) * 1.4;
            else if (style == "animalese_retro") bend_st = (is_last && ph.mark == '?') ? 4.0 : (u2 - 0.45) * 2.2;
            else bend_st = (is_last && ph.mark == '?') ? 2.8 : (is_last && ph.mark == '!') ? 1.5 : 0.0;

            // Warm vowel color formant & low-pass smoothing
            RetroBiquad lp, f1, f2;
            double v_f1 = 420.0 + 360.0 * u1;
            double v_f2 = 1050.0 + 950.0 * u2;
            if (s.tract > 1.08) { v_f1 *= 1.12; v_f2 *= 1.12; }
            else if (s.tract < 0.94) { v_f1 *= 0.88; v_f2 *= 0.88; }
            double lp_cut = (style == "retro_jrpg") ? (metal ? 3800.0 : note_hz * 3.4)
                          : (style == "celeste")    ? 2600.0
                          : (style == "banjo")      ? 2100.0
                                                    : 3200.0;
            lp.set_lowpass(std::clamp(lp_cut, 650.0, 4400.0), 0.75, sr);
            f1.set_bandpass(v_f1, style == "banjo" ? 3.8 : 2.6, sr);
            f2.set_bandpass(v_f2, style == "banjo" ? 4.2 : 3.0, sr);

            double phase = 0.0, phase2 = 0.0;
            auto nbuf = noise(key(sk, "air"), n_samp);
            double prev_n = 0.0;
            const double atk = std::max(0.004, std::min(0.014, dur_s * 0.18));
            const double rel = std::max(0.012, std::min(0.032, dur_s * 0.35));

            for (size_t i = 0; i < n_samp; ++i) {
                double t = double(i) / double(sr);
                double u = double(i) / double(n_samp);
                // Smooth cosine-shaped envelope (zero clicks!)
                double env = 1.0;
                if (t < atk) env = 0.5 - 0.5 * std::cos(3.141592653589793 * t / atk);
                else if (dur_s - t < rel) env = 0.5 - 0.5 * std::cos(3.141592653589793 * (dur_s - t) / rel);
                if (style == "retro_jrpg" || style == "animalese_retro") env *= (0.72 + 0.28 * (1.0 - u));

                double f_now = note_hz * std::exp2((bend_st * u) / 12.0);
                if (s.rough > 0.15) f_now *= 1.0 + 0.012 * s.rough * std::sin(RETRO_TAU * 36.0 * t);
                phase += f_now / double(sr);
                if (phase >= 1.0) phase -= 1.0;
                phase2 += (f_now * 0.5) / double(sr);
                if (phase2 >= 1.0) phase2 -= 1.0;

                // Soft breath noise (1-pole smoothed)
                prev_n = 0.75 * prev_n + 0.25 * nbuf[i];
                double sample = 0.0;

                if (style == "retro_jrpg") {
                    // Warm rounded pulse + triangle (Golden Sun / Undertale feel)
                    double tri = 1.0 - 4.0 * std::abs(phase - 0.5);
                    double duty = metal ? 0.25 : 0.38;
                    double sq = (phase < duty) ? 1.0 : -1.0;
                    double raw = (metal ? 0.75 * sq + 0.25 * tri : 0.45 * sq + 0.55 * tri);
                    if (s.sub > 0.05) raw += 0.22 * s.sub * std::sin(RETRO_TAU * phase2);
                    sample = lp.tick(raw);
                } else if (style == "celeste") {
                    // Warm musical woodwind/vocal chirp (Celeste / Hollow Knight feel)
                    double fund = std::sin(RETRO_TAU * phase);
                    double h2 = 0.28 * std::sin(RETRO_TAU * 2.0 * phase);
                    double h3 = 0.09 * std::sin(RETRO_TAU * 3.0 * phase);
                    double air = (0.12 + 0.15 * s.breath) * prev_n * (1.0 - 0.6 * u);
                    double src = fund + h2 + h3 + air;
                    double vowel_body = 0.55 * f1.tick(src) + 0.22 * f2.tick(src);
                    sample = lp.tick(0.62 * src + 0.38 * vowel_body);
                } else if (style == "banjo") {
                    // Playful bouncy formant-wah voice (Banjo-Kazooie feel)
                    double saw_soft = std::sin(RETRO_TAU * phase) + 0.48 * std::sin(RETRO_TAU * 2.0 * phase) +
                                      0.24 * std::sin(RETRO_TAU * 3.0 * phase) + 0.12 * std::sin(RETRO_TAU * 4.0 * phase);
                    double sub_tone = 0.25 * std::sin(RETRO_TAU * phase2);
                    if (i % 64 == 0) {
                        double sweep = std::sin(3.141592653589793 * u);
                        f1.set_bandpass(v_f1 * (0.78 + 0.45 * sweep), 3.2, sr);
                        f2.set_bandpass(v_f2 * (0.82 + 0.36 * sweep), 3.6, sr);
                    }
                    double shaped = 0.65 * f1.tick(saw_soft) + 0.35 * f2.tick(saw_soft) + sub_tone;
                    sample = lp.tick(shaped + 0.08 * prev_n);
                } else { // animalese_retro
                    // Crisp cute rapid Animal Crossing melodic chirp (zero harsh buzz!)
                    double tri = 1.0 - 4.0 * std::abs(phase - 0.5);
                    double fund = std::sin(RETRO_TAU * phase);
                    double src = 0.65 * fund + 0.35 * tri + 0.08 * prev_n;
                    double v = 0.5 * f1.tick(src) + 0.3 * f2.tick(src);
                    sample = lp.tick(0.55 * src + 0.45 * v);
                }
                double amp = stressed ? 1.0 : 0.82;
                out.push_back(sample * env * amp);
            }
            out.insert(out.end(), n_gap, 0.0);
            ++emitted;
        }
        // Phrase pause
        double p_ms = (ph.mark == ',') ? 70.0 : (ph.mark == '~') ? 220.0 : 140.0;
        if (pi + 1 < parts.size() && emitted < max_syls) {
            out.insert(out.end(), size_t((p_ms * 0.001 / rate) * sr), 0.0);
        }
    }
    out.insert(out.end(), size_t(0.025 * sr), 0.0);
    return out;
}
}  // namespace
}  // namespace tune

extern "C" int32_t tt_render_babble(const char *json, int32_t sr, float **out, int32_t *count) {
    return tune::render_compact(json, sr, out, count, [sr](const tune::Json &j, tune::Speaker s, uint64_t seed) {
        const auto style = tune::label(j, "style", "gibberish");
        if (style == "retro_jrpg" || style == "celeste" || style == "banjo" || style == "animalese_retro") {
            return tune::render_retro_babble(j, s, seed, sr, style);
        }
        return tune::render_speech(tune::plan_babble(j, s, seed), sr, tune::key(seed, "speech", 0), false);
    });
}
