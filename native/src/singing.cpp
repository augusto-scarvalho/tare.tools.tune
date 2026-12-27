#include "singing.hpp"
#include "articulation.hpp"
#include "rng.hpp"
#include <map>

namespace tune {
namespace {
using std::string;
using std::vector;
constexpr double TAU = 6.283185307179586;

struct Syllable {
    vector<Target> phones;
    int vowel = -1;
    bool phrase_end = false;
    bool word_break_vowel = false;
};

vector<Syllable> syllabify(const Json &j) {
    // Use clear sung diction (accent=false) so consonants and unstressed vowels stay intelligible!
    auto phrases = transcribe(label(j, "lyrics"), label(j, "lang", "pt"), false);
    vector<Syllable> syllables;
    for (auto &ph : phrases) {
        for (auto &p : ph.phones) {
            if (syllables.empty() || syllables.back().phones.back().syllable != p.syllable) {
                if (!syllables.empty() && (p.flags & 1) && nucleus(p.sym) &&
                    nucleus(syllables.back().phones.back().sym)) {
                    syllables.back().word_break_vowel = true;
                }
                syllables.emplace_back();
            }
            auto &sy = syllables.back();
            if (nucleus(p.sym)) sy.vowel = int(sy.phones.size());
            sy.phones.push_back(p);
        }
        syllables.back().phrase_end = true;
    }
    // A consonant-only interjection still needs a resonant centre to carry its note.
    for (auto &sy : syllables)
        if (sy.vowel < 0) {
            // The spoken accent can turn a post-tonic /i/ before a vowel into a glide.
            if (sy.phones.back().sym == "j" && !(sy.phones.back().flags & 2)) {
                sy.phones.back().sym = "i";
                sy.vowel = int(sy.phones.size()) - 1;
                continue;
            }
            sy.vowel = int(sy.phones.size());
            sy.phones.back().flags &= ~2;
            sy.phones.push_back({"6", false, 2, sy.phones.back().syllable});
        }
    return syllables;
}

struct Note {
    double midi, beats;
};

vector<Note> score(const Json &j, const vector<Syllable> &sy, uint64_t seed) {
    auto notes = j.get("notes");
    require(!notes || notes->kind == Json::ARR, "notes must be an array");
    vector<Note> out;
    for (auto &n : j.list("notes")) {
        require(n.get("midi") && n.get("beats"), "note needs midi and beats");
        out.push_back({number(n, "midi", 62, 0, 127), number(n, "beats", 1, .01, 320)});
    }
    if (!out.empty()) return out;

    // D Dorian. Mostly stepwise, approaching the final from E or C.
    constexpr int mode[] = {57, 59, 60, 62, 64, 65, 67, 69, 71, 72};
    int degree = 3;
    for (size_t i = 0; i < sy.size(); ++i) {
        bool cadence = sy[i].phrase_end;
        if (cadence)
            degree = 3;
        else if (sy[i + 1].phrase_end)
            degree = degree < 3 ? 2 : 4;
        else if (i) {
            double r = uniform(key(seed, "dorian", uint64_t(i)));
            degree = std::clamp(degree + (r < .12 ? -2 : r < .5 ? -1 : r < .88 ? 1 : 2), 0, 9);
        }
        double beats = cadence ? 1.5 : sy[i].phones[sy[i].vowel].stress ? 1 : .75;
        out.push_back({double(mode[degree]), beats});
    }
    return out;
}

double octave_shift_midi(const vector<Note> &notes, double ref_pitch) {
    // Transpose the entire melody by whole octaves so its median sits comfortably inside the
    // singer's natural vocal range (+0..+7 semitones above speaking pitch), preventing strained
    // falsetto buzz on baritone voices like pt/alex (130 Hz) while letting alto voices sit higher.
    if (notes.empty()) return 0.0;
    vector<double> sorted;
    sorted.reserve(notes.size());
    for (const auto &n : notes) sorted.push_back(n.midi);
    std::sort(sorted.begin(), sorted.end());
    double med_midi = sorted[sorted.size() / 2];
    double med_hz = 440.0 * std::exp2((med_midi - 69.0) / 12.0);
    double target_center = std::clamp(ref_pitch * 1.45, 110.0, 390.0);
    double octaves = std::round(std::log2(target_center / med_hz));
    return octaves * 12.0;
}

double frequency(double midi, double shift_semitones) {
    double hz = 440.0 * std::exp2((midi + shift_semitones - 69.0) / 12.0);
    return std::clamp(hz, 75.0, 520.0);
}

double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}

articulation::Phone phone(const string &s) {
    using namespace articulation;
    static const std::map<string, Phone> inventory = {{"a", pt[0]},
                                                      {"6", {80, 560, 1350, 2550}},
                                                      {"e", pt[2]},
                                                      {"E", pt[3]},
                                                      {"i", pt[4]},
                                                      {"I", en[3]},
                                                      {"o", pt[5]},
                                                      {"O", pt[6]},
                                                      {"u", pt[7]},
                                                      {"U", {70, 410, 1050, 2400}},
                                                      {"@", schwa},
                                                      {"6~", pt[8]},
                                                      {"e~", pt[9]},
                                                      {"o~", pt[10]},
                                                      {"i~", {120, 290, 2200, 2950, 1, .7}},
                                                      {"u~", {120, 320, 800, 2300, 1, .7}},
                                                      {"N", {70, 250, 1900, 2500, .7, 1, 'm'}},
                                                      {"w~", {60, 320, 700, 2300, .85, .7, 'w'}},
                                                      {"j~", {60, 280, 2150, 2950, .85, .7, 'w'}},
                                                      {"L", {75, 300, 2100, 2900, .8, 0, 'l'}},
                                                      {"_", {0, 500, 1500, 2500, 0}},
                                                      {"p", consonants[0]},
                                                      {"b", consonants[1]},
                                                      {"t", consonants[2]},
                                                      {"d", consonants[3]},
                                                      {"k", consonants[4]},
                                                      {"g", consonants[5]},
                                                      {"m", consonants[6]},
                                                      {"n", consonants[7]},
                                                      {"l", consonants[8]},
                                                      {"r", consonants[9]},
                                                      {"s", consonants[10]},
                                                      {"f", consonants[11]},
                                                      {"v", consonants[12]},
                                                      {"z", consonants[13]},
                                                      {"S", consonants[14]},
                                                      {"Z", consonants[15]},
                                                      {"J", consonants[16]},
                                                      {"R", consonants[20]},
                                                      {"h", consonants[20]},
                                                      {"w", consonants[21]},
                                                      {"j", consonants[22]},
                                                      {"tS", consonants[14]},
                                                      {"dZ", consonants[15]}};
    return inventory.at(s);
}
} // namespace

Track song_track(const Json &params, const Speaker &s, uint64_t seed, double bank_pitch = 0.0) {
    auto syllables = syllabify(params);
    auto notes = score(params, syllables, seed);
    double bpm = std::clamp(number(params, "tempo_bpm", 96, -1e308, 1e308), 50., 160.);
    // Preserve exact MIDI intonation unless the caller explicitly asks for wander.
    auto speaker = params.get("speaker");
    double jitter = speaker && speaker->get("jitter") ? s.jitter : 0;
    double hz = number(params, "vibrato_hz", 5.2, 0, 30);
    double cents = number(params, "vibrato_cents", 18, 0, 1200);
    double ref_pitch = bank_pitch > 0 ? bank_pitch : s.pitch;
    double shift_st = octave_shift_midi(notes, ref_pitch);
    double elapsed = 0, previous = 0;
    Track track;
    auto add = [&](Target p, int frames) {
        if (!frames) return;
        p.frames = frames;
        p.seconds = frames * .005;
        track.phones.push_back(p);
    };
    for (size_t i = 0; i < syllables.size(); ++i) {
        auto &sy = syllables[i];
        auto note = notes[i % notes.size()];
        elapsed += note.beats * 60 / bpm;
        require(elapsed <= 120.000001, "song exceeds 120 seconds");
        int frames = int(std::round(elapsed * 200)) - int(track.f0.size());
        int consonants = int(sy.phones.size()) - 1;
        int lead = i == 0 ? 4 : 0;
        // Clear phrase breaths (60 ms) and tiny vowel-hiatus word boundaries (20 ms) keep lyrics intelligible.
        int rest = i + 1 == syllables.size() ? 4
                 : sy.phrase_end            ? std::min(16, std::max(8, frames / 6))
                 : sy.word_break_vowel      ? std::min(4, std::max(2, frames / 14))
                                            : 0;
        if (rest < 2) rest = 0;
        int budget = frames - lead - rest;
        require(budget >= 2 * (consonants + 1), "note too short for syllable");
        int cap = consonants ? std::min((budget - 6) / consonants, std::max(4, budget * 2 / (3 * consonants))) : 0;
        int held = budget;
        for (int j = 0; j < int(sy.phones.size()); ++j)
            if (j != sy.vowel) {
                auto &p = sy.phones[j];
                // Give consonants crisp natural speech clarity (55..110 ms) rather than starving them.
                int want = int(std::round(phone(p.sym).ms * 1.15 / (5 * s.rate)));
                p.frames = std::min(cap, std::clamp(want, 11, 22));
                held -= p.frames;
            }
        add({"_"}, lead);
        for (int j = 0; j < int(sy.phones.size()); ++j) add(sy.phones[j], j == sy.vowel ? held : sy.phones[j].frames);
        add({"_"}, rest);

        double target = frequency(note.midi, shift_st);
        for (int j = 0; j < frames; ++j) {
            double t = j * .005;
            double glide = previous ? std::log2(previous / target) * (1 - smooth(t / .040)) : 0;
            double vib = frames >= 55 ? cents * smooth((t - .16) / .12) * std::sin(TAU * hz * (t - .16)) : 0;
            double f = target * std::exp2(glide + vib / 1200);
            track.f0.push_back(f);
        }
        previous = rest ? 0 : track.f0.back();
    }
    pitch_wander(track.f0, jitter, seed);
    return track;
}

SpeechProgram song_formants(const Track &track, const Speaker &s) {
    using namespace articulation;
    Timeline line;
    for (size_t i = 0; i < track.phones.size(); ++i) {
        auto &p = track.phones[i];
        Phone c = phone(p.sym);
        double ms = p.frames * 5.;
        if (c.type == 'V' || c.type == 'm' || c.type == 'l' || c.type == 'w' || c.type == 'r') {
            line.add(c, ms);
            continue;
        }
        Phone v = schwa;
        for (size_t j = i + 1; j < track.phones.size(); ++j) {
            if (track.phones[j].sym == "_") break;
            if (nucleus(track.phones[j].sym)) {
                v = phone(track.phones[j].sym);
                break;
            }
        }
        // Rescale closure, burst and aspiration together to the allocated consonant slot.
        double start = line.ms;
        size_t first = line.segs.size();
        if (p.sym == "tS" || p.sym == "dZ") line.add(consonants[p.sym == "tS" ? 2 : 3], 55);
        line.consonant(c, v, 1, false, false, false);
        for (size_t k = first; k < line.segs.size(); ++k)
            line.segs[k].start = start + (line.segs[k].start - start) * ms / (line.ms - start);
        line.ms = start + ms;
    }
    SpeechProgram result;
    result.tilt = s.tilt;
    result.jitter = 0; // already part of the shared pitch track
    result.rough = s.rough;
    result.sub = s.sub;
    result.rate = 32;
    Contour pitch;
    for (size_t i = 0; i < track.f0.size(); ++i) pitch.emplace_back(i * 5., track.f0[i]);
    make_frames(result, line, pitch, s, false);
    return result;
}
} // namespace tune

extern "C" int32_t tt_render_singing(const tt_bank *bank, const char *json, int32_t sr, float **out, int32_t *n) {
    using namespace tune;
    return render_compact(
        json, sr, out, n,
        [&](const Json &j, Speaker s, uint64_t seed) {
            double bp = bank_natural_pitch(bank);
            if (bp > 0.0) {
                s.breath = std::max(s.breath, 0.08);
                auto spk = j.get("speaker");
                if (spk && spk->get("pitch")) bp = std::clamp(s.pitch, bp * 0.78, bp * 1.28);
            }
            auto track = song_track(j, s, seed, bp);
            if (!tt_bank_has_plan(bank)) return render_speech(song_formants(track, s), sr, seed, false);
            auto plan = select_units(*bank, std::move(track), s, seed, true);
            auto audio = perform(*bank, plan, sr);
            // The vocoder trims silence and may leave an FFT tail. Preserve the score's clock.
            audio.resize(size_t(std::round(plan.f0.size() * .005 * sr)));
            voice_highpass(audio, sr);
            return audio;
        },
        VOICE_PEAK);
}
