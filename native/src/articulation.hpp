#pragma once
#include "klatt.hpp"
#include "speaker.hpp"
#include <array>

namespace tune::articulation {
using Str = std::string_view;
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
inline double weight(double delta, double width) {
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

inline void make_frames(SpeechProgram &p, const Timeline &line, const Contour &pitch, const Speaker &s,
                        bool smooth_pitch = true) {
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
    if (!smooth_pitch) return; // musical contours already include glide and vibrato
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
}  // namespace tune::articulation
