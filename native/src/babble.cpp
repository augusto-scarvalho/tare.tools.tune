// The compact text frontend retains rhythm and stress without a pronunciation dictionary.
#include "babble.hpp"
#include "speaker.hpp"
#include "rng.hpp"
#include "tare_tune.h"
#include "emotion.hpp"
#include "articulation.hpp"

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

}  // namespace

SpeechProgram plan_babble(const Json &params, Speaker s, uint64_t seed) {
    const auto lang = label(params,"lang","pt"), style = label(params,"style","gibberish");
    const bool english = lang == "en", animalese = style == "animalese", mumble = style == "mumble";
    require(english || lang == "pt","unknown language");
    require(animalese || mumble || style == "gibberish","unknown babble style");
    const auto text = label(params,"text");
    require(text.size() <= 4096, "text too long");
    const auto e = emotion(label(params,"emotion","neutro"));
    const double k = number(params,"intensity",.8,0,1);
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
}  // namespace tune

extern "C" int32_t tt_render_babble(const char *json, int32_t sr, float **out, int32_t *count) {
    return tune::render_compact(json,sr,out,count,[sr](const tune::Json &j, tune::Speaker s, uint64_t seed) {
        return tune::render_speech(tune::plan_babble(j,s,seed),sr,tune::key(seed,"speech",0),false);
    });
}
