// Run prepare_rt2.py <dir>/pt_alex_v2.tvb, then pass <dir> here. No zlib in the native core.
#include "singing.hpp"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace {
using namespace tune;
using Path = std::filesystem::path;
using Clock = std::chrono::steady_clock;
using Audio = std::vector<float>;
constexpr int sr = 48000;
void check(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(std::string(why) + " " + tt_last_error());
}
double ms(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
template <class T> std::vector<T> load(const Path &path) {
    auto size = std::filesystem::file_size(path);
    check(size && size % sizeof(T) == 0, "bad fixture");
    std::vector<T> data(size / sizeof(T));
    std::ifstream f(path, std::ios::binary);
    check(bool(f.read(reinterpret_cast<char *>(data.data()), size)), "fixture read");
    return data;
}

void save(const Path &path, const Audio &audio) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t x) { f.write(reinterpret_cast<const char *>(&x), 4); };
    uint32_t bytes = uint32_t(audio.size() * 4);
    f.write("RIFF", 4);
    u32(bytes + 36);
    f.write("WAVEfmt ", 8);
    u32(16);
    u32(0x10003);
    u32(sr);
    u32(4 * sr);
    u32(0x200004); // mono IEEE float32
    f.write("data", 4);
    u32(bytes);
    f.write(reinterpret_cast<const char *>(audio.data()), bytes);
    check(bool(f), "WAV write");
}

Audio render(const tt_bank *bank, const char *json, bool singing) {
    float *p = nullptr;
    int32_t n = 0;
    int rc = (singing ? tt_render_singing : tt_render_speech_natural)(bank, json, sr, &p, &n);
    check(!rc && p && n > 0, "render");
    std::unique_ptr<float, decltype(&tt_free)> owner(p, tt_free);
    return {p, p + n};
}

void proof(const Path &dir, const char *name, const tt_bank *bank, const char *json, bool singing = false) {
    // Isolated average planning time. render_ms is end-to-end, including planning and finishing.
    auto start = Clock::now();
    for (int i = 0; i < 10; ++i) {
        auto j = Json::parse(json);
        Speaker s(j);
        if (!singing)
            plan_natural(*bank, j, s, seed_of(j));
        else {
            auto track = song_track(j, s, seed_of(j));
            if (bank)
                select_units(*bank, std::move(track), s, seed_of(j), true);
            else
                song_formants(track, s);
        }
    }
    double plan = ms(start) / 10;
    start = Clock::now();
    auto a = render(bank, json, singing);
    auto b = render(bank, json, singing);
    double elapsed = ms(start) / 2;
    check(a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size() * sizeof(float)), "determinism");
    float peak = 0;
    for (float v : a) {
        check(std::isfinite(v), "nonfinite sample");
        peak = std::max(peak, std::abs(v));
    }
    check(peak < .95 && std::abs(peak - VOICE_PEAK) < 1e-6, "peak");
    if (singing) check(a.size() == size_t(std::round(17 * 60. * 200 / 92)) * 240, "note duration");
    save(dir / (std::string(name) + ".wav"), a);
    std::cout << name << " plan_ms=" << plan << " render_ms=" << elapsed << " seconds=" << double(a.size()) / sr
              << " peak=" << peak << std::endl;
}

constexpr auto song = R"({"lyrics":"Sob a lua o ferro canta, guarda firme o nosso lar.","lang":"pt","tempo_bpm":92,
    "notes":[{"midi":62,"beats":1},{"midi":64,"beats":1},{"midi":65,"beats":1},{"midi":69,"beats":1},
             {"midi":67,"beats":1},{"midi":65,"beats":1},{"midi":64,"beats":1},{"midi":62,"beats":1}]})";

void tracks() {
    auto j = Json::parse(song);
    auto track = song_track(j, Speaker(j), 0);
    check(std::abs(track.f0[20] - 293.664768) < .001, "D4");
    check(std::abs(track.f0[32] - track.f0[20]) > .1, "delayed vibrato");
    check(track.f0[131] < track.f0[134] && track.f0[134] < track.f0[138], "portamento");
    auto p = song_formants(track, Speaker(j));
    check(p.frames.size() == 2 * track.f0.size(), "Klatt duration");
    for (size_t k = 0; k < track.f0.size(); ++k) check(p.frames[2 * k].f0 == track.f0[k], "Klatt pitch");
    auto high = Json::parse(R"({"lyrics":"lá","notes":[{"midi":97,"beats":1}],"tempo_bpm":500})");
    auto octave = song_track(high, Speaker(high), 0);
    check(octave.f0.size() == 75 && octave.f0[10] >= 75 && octave.f0[10] <= 520, "octave and tempo");
    std::string phones;
    for (auto &ph : transcribe("Ouçam todos! A feira de pedra abre ao amanhecer!", "pt", true)) {
        for (auto &v : ph.phones) phones += v.sym + (v.stress ? "' " : " ");
        phones += "_ ";
    }
    check(phones == "o' w s 6~ w~ t o' d U s _ a f E' j r 6 dZ I p E' d r 6 a' b r I a U 6 m 6~ J e s e' r _ ",
          "Portuguese phone parity");
}
} // namespace

int main(int argc, char **argv) try {
    check(argc == 2, "pass the fixture directory");
    Path root = argv[1], dir = root / "samples";
    std::filesystem::create_directories(dir);
    auto f0 = load<float>(root / "pt_alex_v2.f0");
    auto env = load<uint8_t>(root / "pt_alex_v2.env"), ap = load<uint8_t>(root / "pt_alex_v2.ap");
    auto json = load<char>(root / "pt_alex_v2.plan");
    json.push_back(0);
    check(ap.size() == 5 * f0.size() && env.size() % f0.size() == 0, "frame shape");
    std::unique_ptr<tt_bank, decltype(&tt_bank_free)> owner(
        tt_bank_new(int(f0.size()), int(env.size() / f0.size()), f0.data(), env.data(), ap.data()), tt_bank_free);
    auto bank = owner.get();
    check(bank && !tt_bank_has_plan(bank) && !tt_bank_has_plan(nullptr), "TVB1 bank");
    float *out = nullptr;
    int32_t n = 1;
    check(tt_render_speech_natural(bank, "{}", sr, &out, &n) && !out && !n, "missing plan");
    constexpr auto generated = R"({"lyrics":"Sing for me","lang":"en","seed":18446744073709551615})";
    check(render(nullptr, generated, true) == render(bank, generated, true), "unindexed fallback");
    auto start = Clock::now();
    check(!tt_bank_set_plan(bank, json.data()) && tt_bank_has_plan(bank), "index");
    std::cout << std::fixed << std::setprecision(3) << "index_ms=" << ms(start) << std::endl;
    check(tt_bank_set_plan(bank, "{}") && tt_bank_has_plan(bank), "invalid replacement");
    tracks();
    proof(dir, "natural_pt_herald", bank,
          R"({"text":"Ouçam todos! A feira de pedra abre ao amanhecer!","emotion":"alegria"})");
    proof(dir, "natural_pt_mourning", bank, R"({"text":"[tristeza] A muralha caiu, mas o nome deles permanece."})");
    proof(dir, "natural_pt_warning", bank, R"({"text":"[raiva] Alto lá! Nenhuma lâmina passa por este portão!"})");
    proof(dir, "singing_natural_ballad", bank, song, true);
    proof(dir, "singing_klatt_ballad", nullptr, song, true);
    render(bank, R"({"text":"[fear:0.5] Who goes there? [whisper] Be quiet…","lang":"en",
                    "speaker":{"pitch":155,"rough":0.2,"drive":1.5,"crush":0.1}})",
           false);
    render(bank, generated, true);
    check(tt_render_singing(bank, R"({"lyrics":"a","notes":[{"midi":62,"beats":0}]})", sr, &out, &n) && !n && !out &&
              *tt_last_error(),
          "invalid note");
    std::cout << "PASS\n";
} catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
}
