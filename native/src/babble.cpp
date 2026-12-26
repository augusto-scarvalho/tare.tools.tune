// The compact text frontend retains rhythm and stress without a pronunciation dictionary.
#include "babble.hpp"
#include "speaker.hpp"
#include "rng.hpp"
#include "tare_tune.h"
#include <array>

namespace tune {
namespace {
using Str = std::string_view;
struct Emotion {
    double pitch = 0, range = 1, rate = 1, tilt = 0, breath = 0, final = 0, jitter = 0, pause = 1;
};

Emotion emotion(std::string name) {
    for (char &c : name) if (c >= 'A' && c <= 'Z') c += 32;
    auto is = [&](std::initializer_list<Str> names) { return std::find(names.begin(),names.end(),name) != names.end(); };
    if (is({"neutro","neutral","normal"})) return {};
    if (is({"alegria","feliz","alegre","happy","joy"})) return {6.3,1.27,.98,1.05,-.11,-1.4};
    if (is({"raiva","bravo","brava","irritado","angry","anger"})) return {4.6,1.27,1.05,1.1,0,-3.5};
    if (is({"tristeza","triste","sad","sadness"})) return {-.2,.97,.92,.25,.13,1.5,0,1.3};
    if (is({"medo","assustado","assustada","fear","scared"})) return {5,1.15,1.12,.4,.15,0,.35};
    if (is({"surpresa","surpreso","surprise","surprised"})) return {4,1.5,.97,.6};
    if (is({"sussurro","whisper","sussurrando"})) return {-1,.7,.9,0,1,0,0,1.2};
    throw std::invalid_argument("unknown emotion");
}

// phonetics.PHONES restricted to babble.INVENTORY. Each row has duration in ms and F1..F3.
struct Phone {
    double ms, f1, f2, f3, av = 1, nasal = 0;
    char type = 'V';
    double af = 0, ab = 0;
};
constexpr Phone pt[] = {
    {120,720,1300,2550},{120,720,1300,2550},{110,400,2050,2650},{100,560,1800,2550},
    {110,290,2250,2950},{110,420,850,2400},{115,580,900,2450},{105,310,800,2300},
    {130,600,1350,2600,1,.7},{125,420,1950,2650,1,.7},{125,430,880,2400,1,.7}
};
constexpr Phone schwa{55,500,1450,2500};
constexpr Phone en[] = {
    {130,650,1750,2500},{120,750,1150,2550},{100,560,1800,2550},{70,390,1990,2600},
    {110,290,2250,2950},{85,620,1200,2550},schwa,{105,310,800,2300},{110,420,850,2400},{110,400,2050,2650}
};
constexpr Phone consonants[] = {
    {75,200,900,2200,0,0,'p',.25,1},{60,200,900,2200,.3,0,'p',.18,1},
    {70,200,1700,2650,0,0,'t',.6},{55,200,1700,2650,.3,0,'t',.4},
    {75,200,1800,2500,0,0,'k',1.1},{60,200,1800,2500,.3,0,'k',.75},
    {70,250,1000,2200,.7,1,'m'},{65,250,1550,2650,.7,1,'m'},
    {60,360,1150,2700,.8,0,'l'},{25,300,1650,2450,.25,0,'r'},
    {95,300,1700,2650,0,0,'s',.5},{90,300,1000,2200,0,0,'f',.15,.8},
    {70,250,1000,2200,.2,0,'f',.45,.8},{70,250,1700,2650,.3,0,'s',.35},
    {95,300,2100,2800,0,0,'S',.6},{70,250,2100,2800,.3,0,'S',.4},
    {80,250,2050,2850,.7,1,'m'}, {}, {}, // PT J, empty, empty
    {65,350,1150,1600,.85,0,'l'},{65,500,1500,2500,0,0,'h'},
    {60,290,620,2300,.85,0,'w'},{60,260,2250,3000,.85,0,'w'}
};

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

// Segment boundaries carry the acoustic targets. Integrating a Hann window across
// each boundary gives coarticulation directly at 400 Hz without a separate 1 ms grid.
struct Segment {
    double start;
    SpeechFrame t{};
    double nasal = 0;
    bool slow = false, burst = false;
};

struct Timeline {
    std::vector<Segment> segs;
    double ms = 0;
    Segment &add(Phone p, double duration) {
        auto &s = segs.emplace_back(Segment{ms});
        ms += duration;
        require(ms <= 120000, "babble exceeds 120 seconds");
        auto &t = s.t;
        t.f[0] = p.f1; t.f[1] = p.f2; t.f[2] = p.f3;
        t.b[0] = 60+.05*p.f1; t.b[1] = 70+.03*p.f2; t.b[2] = 110+.03*p.f3;
        if (p.type == 'm') {
            t.b[0] = 80; t.b[1] = 200; t.b[2] = 300;
        } else if (Str("ptksSf").find(p.type) != Str::npos) {
            t.b[0] = 80; t.b[1] = 400; t.b[2] = 500;
        }
        s.nasal = p.nasal;
        s.slow = p.type == 'l' || p.type == 'w';
        t.fnz = p.type == 'm' ? 450 : 270 + 330*p.nasal;
        t.av = p.av;
        t.fa = 3000; t.wa = 1000; t.fb = 5000; t.wb = 1500;
        return s;
    }
    void pause(double duration) {
        const auto &f = segs.back().t.f;
        add({0,f[0],f[1],f[2],0},duration);
    }
    void consonant(Phone c, const Phone &v, double scale, bool english, bool stressed, bool initial) {
        if (!c.ms) return;
        if (c.type == 'k') {
            c.f2 = std::clamp(v.f2*1.1+200,1100.,2500.);
            c.f3 = std::max(v.f3,c.f2+450);
        }
        if (c.type == 'w' && initial) { c.ms *= 1.5; c.av = .4; }
        if (c.type == 'h') {
            add({0,v.f1,v.f2,v.f3,0}, c.ms*scale).t.ah = .6;
            return;
        }
        bool stop = c.type == 'k' || c.type == 'p' || c.type == 't';
        if (stop) add(c,c.ms*scale);
        auto &s = add(c,stop ? (c.type == 'k' ? 16 : 8) : c.ms*scale);
        s.burst = stop;
        auto &t = s.t;
        t.af = c.af*(stop ? .4 : 1);
        t.ab = c.ab;
        auto bands = [&](double a, double wa, double ga, double b, double wb, double gb) {
            t.fa = a; t.wa = wa; t.ga = ga; t.fb = b; t.wb = wb; t.gb = gb;
        };
        switch (c.type) {
            case 's': bands(5200,1000,.55,7000,1800,1); break;
            case 'S': bands(2700,500,.8,4000,1200,1); break;
            case 'f': bands(7500,3000,.35,5000,1500,0); break;
            case 't': bands(4500,1500,1,3000,1000,.4); break;
            case 'k': bands(c.f2*1.05,450,1,c.f3*1.1,700,.35); break;
        }
        if (stop && !c.av) {
            double vot = english ? (stressed ? 55 : 25) : 16;
            c.f1 = (c.f1+v.f1)/2; c.f2 = (c.f2+v.f2)/2; c.f3 = (c.f3+v.f3)/2;
            add(c,vot*scale*(c.type == 'k' ? 1.8 : 1)).t.ah = .3;
        }
    }
};

using Contour = std::vector<std::pair<double,double>>;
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

double weight(double delta, double width) {
    // Integral of a raised cosine, tabulated on a normalized [-1/2, 1/2] domain.
    static const auto table = [] {
        std::array<double,1025> w{};
        for (int i=0; i<=1024; ++i) {
            double t = i/1024.;
            w[i] = t - std::sin(6.283185307179586*t)/6.283185307179586;
        }
        return w;
    }();
    return table[int(std::clamp(512.+1024.*delta/width,0.,1024.))];
}

void make_frames(SpeechProgram &p, const Timeline &line, const Contour &pitch, const Speaker &s) {
    auto &segs = line.segs;
    double tract = s.tract, bw = std::sqrt(tract);
    p.frames.reserve(size_t(line.ms/2.5)+1);
    size_t j = 0, point = 0;
    for (double ms = 0; ms < line.ms; ms += 2.5) {
        while (j+1 < segs.size() && segs[j+1].start <= ms) ++j;
        while (point+1 < pitch.size() && pitch[point+1].first <= ms) ++point;
        const auto &seg = segs[j];
        auto &t = p.frames.emplace_back(seg.t);
        t.f0 = pitch[point].second;
        if (point+1 < pitch.size()) {
            auto [time,hz] = pitch[point+1];
            t.f0 += (hz-t.f0)*(ms-pitch[point].first)/(time-pitch[point].first);
        }
        double nasal = seg.nasal;
        size_t k = j;
        while (k && ms-segs[k].start < 40) --k;
        for (++k; k < segs.size() && segs[k].start < ms+40; ++k) {
            const auto &a = segs[k-1], &b = segs[k];
            double d = ms-b.start;
            auto w = [d](double width) { return weight(d,width)-(d >= 0); };
            double formant = w(a.slow || b.slow ? 80 : 28);
            for (int h = 0; h < 3; ++h) {
                bool nasal_edge = !h && seg.nasal > 0;
                t.f[h] += (b.t.f[h]-a.t.f[h])*(nasal_edge ? w(6) : formant);
                t.b[h] += (b.t.b[h]-a.t.b[h])*w(nasal_edge ? 4 : 10);
            }
            t.fnz += (b.t.fnz-a.t.fnz)*w(8);
            nasal += (b.nasal-a.nasal)*w(8);
            t.av += (b.t.av-a.t.av)*w(6);
            t.ah += (b.t.ah-a.t.ah)*w(6);
            t.af += b.t.af*w(b.burst ? 2 : 14) - a.t.af*w(a.burst ? 2 : 14);
        }
        t.ah += (std::max(0.,s.breath)+.9*s.whisper)*t.av;
        t.av *= 1-s.whisper;
        t.b[0] *= 1+.8*nasal;
        t.f[3] = 3500; t.f[4] = 4500; t.b[3] = 250; t.b[4] = 300;
        for (int h=0; h<5; ++h) { t.f[h] *= tract; t.b[h] *= bw; }
        t.fnp = 270*tract; t.fnz *= tract;
        t.fa *= tract; t.fb *= tract; t.wa *= tract; t.wb *= tract;
    }
    // 60 ms Hann smoothing for pitch, keeping both ends clamped.
    std::vector<double> hz;
    for (auto &t : p.frames) hz.push_back(t.f0);
    for (int i=0; i<int(hz.size()); ++i) {
        double f = 0;
        for (int d=-12; d<=12; ++d)
            f += hz[std::clamp(i+d,0,int(hz.size())-1)]*(weight(d+.5,24)-weight(d-.5,24));
        p.frames[i].f0 = f;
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
