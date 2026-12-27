#include "tare_stream.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <string>
#include <vector>

// Standalone, single-threaded allocation probe. Count C++ allocations only
// during the callback, including the first block and any score changes.
static bool rendering = false;
static size_t allocations = 0;
void *operator new(size_t n) {
    if (rendering) ++allocations;
    if (auto p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void *operator new[](size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }
void operator delete[](void *p, size_t) noexcept { std::free(p); }

namespace {
constexpr int rate = 48000;
constexpr uint64_t seed = 0xd12a988ae83a7621ULL;
const std::string dir = R"(C:\projects\auto-tactics-workspace\runs\audio-curation\tune_rt1\stream_samples\)";
constexpr char all[] = R"({"wind":1,"wind_gust":1,"foliage":1,"rain":1,"thunder":1,"water":1,"fire":1,"birds":1,"forge":1,"crowd_bed":1})";
constexpr char jig[] = R"({"mood":"festival_jig","vocalize":true})";
constexpr char safe[] = R"({"birds":0.9,"danger":0})";
constexpr char danger[] = R"({"birds":0.9,"danger":0.9})";
using Audio = std::vector<float>;

void check(bool ok, const char *what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        std::exit(1);
    }
}
struct Stream {
    tt_ambient *a = nullptr;
    tt_bard *b = nullptr;
    Stream(bool bard, const char *params) {
        if (bard) b = tt_bard_new(seed, rate);
        else a = tt_ambient_new(seed, rate);
        configure(params);
    }
    ~Stream() { tt_ambient_free(a); tt_bard_free(b); }
    void configure(const char *params) {
        check((a ? tt_ambient_set_params(a, params) : tt_bard_configure(b, params)) == 0, params);
    }
    void block(float *p, int frames) {
        rendering = true;
        int result = a ? tt_ambient_render_block(a, p, frames) : tt_bard_render_block(b, p, frames);
        rendering = false;
        check(result == 0, "render");
    }
    void render(float *p, int n, int size = 512) {
        while (n > 0) {
            int frames = std::min(size, n);
            block(p, frames);
            p += frames * 2;
            n -= frames;
        }
    }
};

bool clean = true;
void inspect(const char *name, const Audio &data) {
    float peak = 0, jump = 0;
    size_t where = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        check(std::isfinite(data[i]), "non-finite sample");
        peak = std::max(peak, std::abs(data[i]));
        if (i >= 2 && std::abs(data[i] - data[i-2]) > jump) {
            jump = std::abs(data[i] - data[i-2]);
            where = i / 2;
        }
    }
    std::printf("%-28s peak %.5f max jump %.5f at %.4fs\n", name, peak, jump, double(where) / rate);
    clean &= peak > .001f && peak < .92f && jump < .08f;
}

void deterministic(bool bard) {
    const char *params = bard ? jig : all;
    Stream one(bard, params), two(bard, params);
    Audio x(rate * 2 * 12), y(x.size());
    int frames = int(x.size() / 2);
    one.render(x.data(), frames);
    two.render(y.data(), frames, 237);
    check(!std::memcmp(x.data(), y.data(), x.size() * sizeof(float)), "fresh determinism");
    if (bard) tt_bard_reset(two.b, seed);
    else tt_ambient_reset(two.a, seed);
    two.render(y.data(), frames, 513);
    check(!std::memcmp(x.data(), y.data(), x.size() * sizeof(float)), "reset determinism");
    std::printf("%s fresh + reset bit-identical across 512/237/513 frames\n", bard ? "bard" : "ambient");
    inspect(bard ? "bard four voices" : "ambient all layers", x);
    int n = rate + 13;
    one.render(x.data(), n);
    one.configure(bard ? R"({"mood":"victory_epic","seed":18446744073709551615,"tempo_bpm":160,"volume":1})"
                       : R"({"danger":1,"time_of_day":1,"interior_muffle":1,"master_gain":1,"wind":0,"rain":0})");
    one.render(x.data() + n * 2, n);
    one.configure(bard ? R"({"playing":false})" : R"({"master_gain":0})");
    one.render(x.data() + n * 4, n);
    one.configure(bard ? R"({"playing":true,"mood":"road_ballad","tempo_bpm":0})" : all);
    if (!bard) one.configure(R"({"master_gain":0.7,"danger":0,"interior_muffle":0})");
    one.render(x.data() + n * 6, frames - 3 * n);
    inspect(bard ? "bard changes" : "ambient changes", x);
}

// Two cascaded Butterworth high passes at 2 kHz, both channels.
double bird_band(const char *params) {
    Stream s(false, params);
    Audio data(rate * 2 * 10);
    s.render(data.data(), 10 * rate);
    double k = std::tan(3.141592653589793 * 2000 / rate);
    double b = 1 / (1 + std::sqrt(2.) * k + k * k);
    double a1 = 2 * (k * k - 1) * b, a2 = (1 - std::sqrt(2.) * k + k*k) * b;
    double z1[2][2]{}, z2[2][2]{}, power = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        int c = i % 2;
        double x = data[i];
        for (int j = 0; j < 2; ++j) {
            double y = b * x + z1[c][j];
            z1[c][j] = -2 * b * x - a1 * y + z2[c][j];
            z2[c][j] = b * x - a2 * y;
            x = y;
        }
        power += x * x;
    }
    return std::sqrt(power / data.size());
}

void benchmark(bool bard) {
    Stream stream(bard, bard ? jig : all);
    float block[1024];
    auto second = [&] {
        for (int i = 0; i < rate; i += 512) stream.block(block, std::min(512, rate - i));
    };
    second();
    std::array<double, 31> ms{};
    for (double &sample : ms) {
        auto start = std::chrono::steady_clock::now();
        second();
        sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    std::sort(ms.begin(), ms.end());
    std::printf("%s median %.3f ms/sec (p90 %.3f, 48 kHz stereo, blocks of 512)\n",
                bard ? "bard" : "ambient", ms[15], ms[27]);
    clean &= ms[15] < (bard ? 3 : 4);
}

void proof(const char *name, const char *params, const char *change = nullptr) {
    Stream stream(std::strncmp(name, "bard_", 5) == 0, params);
    Audio data(rate * 12 * 2);
    stream.render(data.data(), rate * 6);
    if (change) stream.configure(change);
    stream.render(data.data() + rate * 12, rate * 6);
    inspect(name, data);
    std::ofstream f(dir + name + ".wav", std::ios::binary);
    auto word = [&](uint32_t v) { f.put(char(v)); f.put(char(v >> 8)); };
    auto dword = [&](uint32_t v) { word(v); word(v >> 16); };
    f.write("RIFF", 4);
    dword(36 + data.size() * 2);
    f.write("WAVEfmt ", 8);
    dword(16);
    word(1);
    word(2);
    dword(rate);
    dword(rate * 4);
    word(4);
    word(16);
    f.write("data", 4);
    dword(data.size() * 2);
    for (float x : data) word(uint16_t(std::lround(x * 32767)));
    f.close();
    check(bool(f), "writing WAV");
}
}

int main() {
    deterministic(false);
    deterministic(true);
    double day = bird_band(safe), muted = bird_band(danger);
    std::printf("10 s above 2 kHz RMS: safe %.9f danger %.9f\n", day, muted);
    check(day > .0001 && muted < day * .05, "danger suppression");
    double ck_safe = bird_band(R"({"crickets":0.9,"danger":0})");
    double ck_danger = bird_band(R"({"crickets":0.9,"danger":0.9})");
    std::printf("10 s crickets >2kHz RMS: safe %.9f danger %.9f\n", ck_safe, ck_danger);
    check(ck_safe > .0001 && ck_danger < ck_safe * .05, "cricket danger suppression");
    {
        Stream s3(false, R"({"crickets":0.8,"cave_drip":0.85,"steam":0.7,"lava":0.8,"tavern_clink":0.8,"dread":0.75})");
        Audio buf(rate * 2 * 6);
        s3.render(buf.data(), rate * 6);
        inspect("ambient s3 six channels", buf);
    }
    benchmark(false);
    benchmark(true);
    proof("forest_day", R"({"wind":0.35,"wind_gust":0.35,"foliage":0.55,"water":0.45,"birds":0.85,"time_of_day":0.2,"danger":0})");
    proof("forest_night", R"({"wind":0.25,"foliage":0.35,"water":0.25,"birds":0.8,"crickets":0.85,"time_of_day":0.9,"danger":0})");
    proof("forest_danger_silence", safe, R"({"birds":0.9,"danger":0.95})");
    proof("rain_interior", R"({"rain":0.8,"thunder":0.5,"fire":0.65,"interior_muffle":0.75})");
    proof("tavern_hearth_forge", R"({"fire":0.55,"crowd_bed":0.6,"tavern_clink":0.8,"forge":0.45,"interior_muffle":0.35})");
    proof("forge_anvil_fantasy", R"({"fire":0.45,"forge":0.92,"interior_muffle":0.18})");
    proof("sewer_cave_drip", R"({"cave_drip":0.9,"water":0.35,"interior_muffle":0.55})");
    proof("bathhouse_steam", R"({"steam":0.85,"water":0.45,"interior_muffle":0.45})");
    proof("volcanic_lava_dread", R"({"lava":0.88,"forge":0.35,"dread":0.75,"interior_muffle":0.4})");
    proof("bard_tavern_merry", R"({"mood":"tavern_merry","vocalize":false})");
    proof("bard_road_ballad", R"({"mood":"road_ballad","vocalize":false})");
    proof("bard_festival_jig", jig);
    proof("bard_elegy", R"({"mood":"elegy","vocalize":true})");
    std::printf("Render allocations: %zu\n", allocations);
    check(!allocations, "render allocation");
    check(clean, "audio or CPU limits");
    return 0;
}
