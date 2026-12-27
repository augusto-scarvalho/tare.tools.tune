// Common validation and output ownership for the compact voice APIs.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <new>
#include "json.hpp"

namespace tune {
extern thread_local std::string last_error;
void voice_highpass(std::vector<double> &audio, int sr);

inline void require(bool ok, const char *message) {
    if (!ok) throw std::invalid_argument(message);
}

inline double number(const Json &j, const char *name, double fallback, double lo, double hi) {
    const Json *v = j.get(name);
    if (!v) return fallback;
    if (v->kind != Json::NUM || !(v->num >= lo && v->num <= hi))
        throw std::invalid_argument(std::string("invalid ") + name);
    return v->num;
}

inline std::string label(const Json &j, const char *name, const char *fallback = nullptr) {
    const Json *v = j.get(name);
    if (!v && fallback) return fallback;
    if (!v || v->kind != Json::STR || v->str.empty())
        throw std::invalid_argument(std::string("missing or invalid ") + name);
    return v->str;
}

inline uint64_t seed_of(const Json &j, const char *name = "seed") {
    const Json *v = j.get(name);
    if (!v) return 0;
    require(v->integer && v->num >= 0, "expected unsigned integer");
    return v->whole;
}

struct Speaker {
    double pitch, tract, range, rate, breath, whisper, tilt, jitter, rough, sub, crush, drive;

    explicit Speaker(const Json &params) {
        const Json empty;
        const auto *obj = params.get("speaker");
        require(!obj || obj->kind == Json::OBJ, "speaker must be an object");
        const Json &s = obj ? *obj : empty;
        pitch = number(s, "pitch", 120, 20, 2000);
        tract = number(s, "tract", 1, .25, 3);
        range = number(s, "range", 1, 0, 4);
        rate = number(s, "rate", 1, .1, 10);
        breath = number(s, "breath", .05, -1, 1);
        whisper = number(s, "whisper", 0, 0, 1);
        tilt = number(s, "tilt", 3000, 1, 96000);
        jitter = number(s, "jitter", .12, 0, 12);
        rough = number(s, "rough", 0, 0, 1);
        sub = number(s, "sub", 0, 0, 1);
        crush = number(s, "crush", 0, 0, 1);
        drive = number(s, "drive", 0, 0, 100);
    }
};

template<class Render>
int32_t render_compact(const char *json, int sr, float **out, int32_t *count, Render render,
                       double target_peak = .89) {
    last_error.clear();
    if (out) *out = nullptr;
    if (count) *count = 0;
    try {
        require(json && out && count && sr >= 8000 && sr <= 192000, "bad render arguments");
        require(std::string_view(json).size() <= 65536, "params too long");
        const auto params = Json::parse(json);
        require(params.kind == Json::OBJ, "params must be an object");
        const Speaker s(params);
        auto samples = render(params, s, seed_of(params));
        require(samples.size() >= 2, "empty render");
        const size_t fade = std::min(samples.size(),size_t(.004*sr));
        auto fade_tail = [&] {
            for (size_t i=0; i<fade; ++i) samples[samples.size()-1-i] *= double(i)/(fade-1);
        };
        if (!s.crush && !s.drive) fade_tail();
        double peak = 0;
        for (double x : samples) {
            if (!std::isfinite(x)) throw std::runtime_error("nonfinite audio");
            peak = std::max(peak, std::abs(x));
        }
        if (s.crush || s.drive) {
            const int hold = 1 + int(11 * s.crush);
            const double levels = std::exp2(14 - 10 * s.crush);
            double held = 0, scale = 1 / (peak + 1e-12);
            for (size_t i = 0; i < samples.size(); ++i) {
                if (i % hold == 0) {
                    held = samples[i] * scale;
                    if (s.crush) held = std::nearbyint(held * levels) / levels;
                    if (s.drive) held = std::tanh(s.drive * held);
                }
                samples[i] = held;
            }
            fade_tail();
            peak = 0;
            for (double x : samples) peak = std::max(peak, std::abs(x));
        }
        require(peak > 0 && std::isfinite(peak), "invalid or silent render");
        auto *buf = static_cast<float *>(std::malloc(samples.size() * sizeof(float)));
        if (!buf) throw std::bad_alloc();
        double scale = target_peak / peak;
        for (size_t i = 0; i < samples.size(); ++i) buf[i] = float(samples[i] * scale);
        *out = buf;
        *count = int32_t(samples.size());
        return 0;
    } catch (const std::bad_alloc &) {
        last_error = "out of memory";
        return 2;
    } catch (const std::exception &e) {
        last_error = e.what();
        return 1;
    }
}
}  // namespace tune
