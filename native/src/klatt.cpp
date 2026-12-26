// speech/klatt.py. Direct form I retains the input/output history when a block changes coefficients.
#include "klatt.hpp"
#include "rng.hpp"
#include "speaker.hpp"
#include <array>

namespace tune {
SpeechProgram read_speech(const Json &j) {
    SpeechProgram p;
    p.frame_rate = number(j, "frame_rate", 400, 1, 192000);
    p.tilt = number(j, "tilt", 3000, 1, 192000);
    p.jitter = number(j, "jitter", .1, 0, 24);
    p.sub = number(j, "sub", 0, 0, 2);
    p.gain = number(j, "gain", 1, -100, 100);
    if (j.get("rough")) {
        auto &r = j.list("rough");
        require(r.size() == 2 && r[0].kind == Json::NUM && r[1].kind == Json::NUM &&
                std::abs(r[0].num) <= 2 && std::abs(r[1].num) <= 20000, "invalid rough modulation");
        p.rough = r[0].num;
        p.rate = r[1].num;
    }
    auto tr = j.get("frames");
    require(tr && !tr->list("f0").empty(), "missing speech frames");
    p.frames.resize(tr->list("f0").size());
    auto track = [&](const char *name, auto field, bool positive = true) {
        const auto &v = tr->list(name);
        require(v.size() == p.frames.size(), "missing or unequal speech tracks");
        for (size_t i = 0; i < v.size(); ++i) {
            require(v[i].kind == Json::NUM && std::abs(v[i].num) <= 200000 &&
                    (!positive || v[i].num >= .01), "invalid speech value");
            field(p.frames[i]) = v[i].num;
        }
    };
    track("f0", [](auto &x) -> double& { return x.f0; }, false);
    track("av", [](auto &x) -> double& { return x.av; }, false);
    track("ah", [](auto &x) -> double& { return x.ah; }, false);
    track("af", [](auto &x) -> double& { return x.af; }, false);
    track("ab", [](auto &x) -> double& { return x.ab; }, false);
    track("ga", [](auto &x) -> double& { return x.ga; }, false);
    track("gb", [](auto &x) -> double& { return x.gb; }, false);
    track("fa", [](auto &x) -> double& { return x.fa; });
    track("wa", [](auto &x) -> double& { return x.wa; });
    track("fb", [](auto &x) -> double& { return x.fb; });
    track("wb", [](auto &x) -> double& { return x.wb; });
    track("fnp", [](auto &x) -> double& { return x.fnp; });
    track("fnz", [](auto &x) -> double& { return x.fnz; });
    for (int k = 0; k < 5; ++k) {
        track(("f" + std::to_string(k+1)).c_str(), [k](auto &x) -> double& { return x.f[k]; });
        track(("b" + std::to_string(k+1)).c_str(), [k](auto &x) -> double& { return x.b[k]; });
    }
    return p;
}

namespace {
constexpr int BLOCK = 48;
constexpr double PI = 3.141592653589793, FRIC_GAIN = 2.8;

struct Resonator {
    double hz = 0, bw = 0, a = 0, b = 0, c = 0, y1 = 0, y2 = 0;
    void set(double f, double width, double rad) {
        if (f == hz && width == bw) return;
        hz = f;
        bw = width;
        double r = std::exp(-.5 * rad * bw);
        b = 2 * r * std::cos(rad * hz);
        c = -r*r;
        a = 1 - b - c;
    }
    double pole(double x) {
        double y = a*x + (b*y1 + c*y2);
        y2 = y1;
        return y1 = y;
    }
    double zero(double x) {
        double y = (x - (b*y1 + c*y2)) / a;
        y2 = y1;
        y1 = x;
        return y;
    }
};

// Both bandpasses and the Butterworth bypass share the same frication input history.
struct Band {
    double a = 0, b = 0, c = 0, y1 = 0, y2 = 0;
    void set(double f, double bw, double rad) {
        double w = rad*f, alpha = std::sin(w) * std::min(bw, f) / (2*f);
        a = alpha / (1+alpha);
        b = 2*std::cos(w) / (1+alpha);
        c = (alpha-1) / (1+alpha);
    }
    double tick(double diff) {
        double y = a*diff + (b*y1 + c*y2);
        y2 = y1;
        return y1 = y;
    }
};

struct Highpass : Band {
    double x1 = 0, x2 = 0;
    Highpass(double f, int sr) {
        double k = std::tan(PI*f/sr);
        a = 1 / (1 + std::sqrt(2.)*k + k*k);
        b = 2 * (1-k*k)*a;
        c = -(1 - std::sqrt(2.)*k + k*k)*a;
    }
    double filter(double x) {
        double y = tick(x - 2*x1 + x2);
        x2 = x1;
        x1 = x;
        return y;
    }
};

struct Wander {
    std::vector<double> points;
    double step;
    Wander(uint64_t seed, int n, int sr, int rate)
        : points(noise(seed, int(double(n)/sr*rate)+2)), step(double(points.size()-1)/(n-1)) {
        points.push_back(points.back());
    }
    double at(int i) const {
        double t = i*step;
        int j = int(t);
        return points[j] + (t-j)*(points[j+1]-points[j]);
    }
};

double white(uint64_t seed, int i) { return 2*uniform(fmix(seed + (i+1)*GOLDEN))-1; }

// Trigonometric modulation in cycles. Linear interpolation bounds the amplitude
// error by 3e-7 and keeps the table small enough for the audio thread's L1 cache.
double cosine(double phase) {
    static const auto table = [] {
        std::array<double,4097> t{};
        for (int i=0; i<=4096; ++i) t[i] = std::cos((2*PI/4096)*i);
        return t;
    }();
    double t = phase*4096;
    auto index = static_cast<int64_t>(t);
    int j = index & 4095;
    return table[j] + (t-index)*(table[j+1]-table[j]);
}

double pitch_factor(double semis) {
    if (std::abs(semis) > .75) return std::exp2(semis/12);
    double x = semis*(.6931471805599453/12);
    return 1+x*(1+x*(.5+x*(1./6+x*(1./24+x*(1./120+x/720)))));
}
}  // namespace

std::vector<double> render_speech(const SpeechProgram &p, int sr, uint64_t seed, bool normalize) {
    require(sr > 2400 && sr <= 192000 && !p.frames.empty() && p.duration()*sr <= 24000000, "invalid speech length or rate");
    const int n = std::max(BLOCK, int(p.duration()*sr)), last = int(p.frames.size())-1;
    std::vector<double> out(n);
    const double rad = 2*PI/sr, step = p.frame_rate/sr, limit = .45*sr, inv = 1./sr;
    const double k = std::tan(PI*std::min(p.tilt, limit)/sr), lp = k/(1+k);
    const uint64_t air = key(seed, "aspiration"), hiss = key(seed, "frication");
    Wander jitter(key(seed, "jitter"), n, sr, 30), rough(key(seed, "rough"), n, sr, 8);
    Resonator np, nz, f[5];
    Band a, b;
    Highpass flat(1200, sr), hp(60, sr);
    double cycles = 0, tilt = 0;
    bool fric_tail = false;
    // Keep the duration of a trailing pause but stop processing after the
    // filters decay. Babble's narrowest pole is wider than 30 Hz.
    int stop_sample = n;
    if (!normalize) {
        int silent = last+1;
        while (silent > 0) {
            const auto &x = p.frames[silent-1];
            if (x.av || x.ah || x.af) break;
            --silent;
        }
        stop_sample = std::min(n, int(silent/step)+sr/3);
    }
    for (int start = 0; start < stop_sample; start += BLOCK) {
        const double t = (start + BLOCK/2)*step;
        const int j = std::min(last, int(t));
        const auto &l = p.frames[j], &r = p.frames[std::min(j+1,last)];
        auto mix = [w=t-j](double x, double y) { return x + w*(y-x); };
        np.set(mix(l.fnp,r.fnp), 100, rad);
        nz.set(mix(l.fnz,r.fnz), 100, rad);
        for (int h = 0; h < 5; ++h)
            f[h].set(std::min(limit,mix(l.f[h],r.f[h])), mix(l.b[h],r.b[h]), rad);
        a.set(std::min(limit,mix(l.fa,r.fa)), mix(l.wa,r.wa), rad);
        b.set(std::min(limit,mix(l.fb,r.fb)), mix(l.wb,r.wb), rad);
        // Stop filtering only once the frication tail is inaudible. Subnormal
        // filter states otherwise make long vowels disproportionately expensive.
        if (fric_tail && std::abs(a.y1)+std::abs(a.y2)+std::abs(b.y1)+std::abs(b.y2)
            +std::abs(flat.y1)+std::abs(flat.y2)+std::abs(flat.x1)+std::abs(flat.x2) < 1e-24) {
            a.y1 = a.y2 = b.y1 = b.y2 = flat.y1 = flat.y2 = flat.x1 = flat.x2 = 0;
            fric_tail = false;
        }
        const int end = std::min(start+BLOCK,n);
        double parallel[BLOCK], amplitude[BLOCK];
        bool use_parallel = false;
        // Split the block at frame and noise knots. Within each span all tracks
        // are ramps, including the logarithm of the jitter multiplier.
        for (int i = start; i < end;) {
            int m = std::min(int(i*step+1e-10),last);
            const auto &x = p.frames[m], &y = p.frames[std::min(m+1,last)];
            int stop = end;
            auto split = [&](double rate) {
                double knot = (int(i*rate+1e-10)+1)/rate;
                if (knot < stop) stop = std::max(i+1,int(std::ceil(knot-1e-10)));
            };
            split(step);
            split(jitter.step);
            const double w = i*step-m;
            auto at = [w](double u, double v) { return u + w*(v-u); };
            double hz = at(x.f0,y.f0)*inv, dh = (y.f0-x.f0)*step*inv;
            double av = at(x.av,y.av), ah = at(x.ah,y.ah);
            double dav = (y.av-x.av)*step, dah = (y.ah-x.ah)*step;
            double factor = pitch_factor(p.jitter*jitter.at(i));
            double ratio = pitch_factor(p.jitter*(jitter.at(i+1)-jitter.at(i)));
            bool active = x.af || y.af || fric_tail;
            if (active && !use_parallel) {
                std::fill_n(parallel,i-start,0.);
                use_parallel = true;
            }
            for (; i < stop; ++i, hz+=dh, av+=dav, ah+=dah, factor*=ratio) {
                double dt = std::clamp(hz*factor,20*inv,.45);
                cycles += dt;
                double ph = cycles-int(cycles), saw = 2*ph-1;
                if (ph < dt) {
                    double u = ph/dt;
                    saw -= 2*u-u*u-1;
                } else if (ph > 1-dt) {
                    double u = (ph-1)/dt;
                    saw -= u*u+2*u+1;
                }
                double voice = lp*saw+tilt;
                tilt = lp*saw+(1-2*lp)*voice;
                double swell;
                if (p.sub) {
                    double sub = cosine(.5*cycles);
                    voice *= 1+p.sub*sub;
                    swell = sub*sub-1;
                } else {
                    swell = .5*cosine(ph)-.5;
                }
                double mod = std::clamp(2*av,0.,1.)*swell;
                out[i] = av*voice + .7*ah*white(air,i)*(1+.6*mod);
                if (active) {
                    auto sample = [u=i*step-m](double v, double z) { return v + u*(z-v); };
                    double fric = sample(x.af,y.af)*white(hiss,i)*(1+.5*mod);
                    double diff = fric-flat.x2;
                    double par = sample(x.ga,y.ga)*a.tick(diff) + sample(x.gb,y.gb)*b.tick(diff);
                    parallel[i-start] = FRIC_GAIN*(par + .5*sample(x.ab,y.ab)*flat.filter(fric));
                    fric_tail = true;
                }
            }
        }
        if (p.rough) {
            const double depth = .5*p.rough;
            for (int i=start; i<end; ++i)
                amplitude[i-start] = 1-depth-depth*cosine(1.75+inv*p.rate*i+(3/(2*PI))*rough.at(i));
        }
        for (int i=start; i<end; ++i) {
            double v = nz.zero(np.pole(out[i]));
            v = f[4].pole(f[3].pole(f[2].pole(f[1].pole(f[0].pole(v)))));
            if (use_parallel) v += parallel[i-start];
            if (p.rough) v *= amplitude[i-start];
            out[i] = hp.filter(v);
        }
    }
    if (normalize) {
        double peak = 0;
        for (double v : out) peak = std::max(peak,std::abs(v));
        require(std::isfinite(peak), "unstable speech");
        for (double &v : out) v *= p.gain/(peak+1e-12);
    }
    return out;
}
}  // namespace tune
