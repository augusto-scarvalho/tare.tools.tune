// Pass the output directory containing barks.tbb, klatt_pt.json and klatt_pt.f64.
// Python fixtures (p is the output pathlib.Path, PYTHONPATH=src):
//   from tare.tools.tune.speech import Speaker, tbb
//   from tare.tools.tune.render import render
//   v = Speaker.preset("deep").voice("Alto l\u00e1! Quem vem?", lang="pt")
//   (p/"klatt_pt.json").write_text(v.to_json(), encoding="utf8")
//   render(v,48000).astype("<f8").tofile(p/"klatt_pt.f64")
//   tbb.export(p/"barks.tbb")
#include "tare_tune.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
using Audio = std::vector<float>;
using Path = std::filesystem::path;
constexpr int sr = 48000;
void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(std::string(what)+" "+tt_last_error());
}

std::string read(const Path &p) {
    std::ifstream f(p,std::ios::binary);
    check(bool(f),"missing fixture");
    return {std::istreambuf_iterator<char>(f),{}};
}

void save(const Path &p, const Audio &audio) {
    std::ofstream f(p,std::ios::binary);
    auto u32 = [&](uint32_t x) { f.write(reinterpret_cast<const char*>(&x),4); };
    uint32_t bytes = uint32_t(audio.size()*4);
    f.write("RIFF",4); u32(bytes+36); f.write("WAVEfmt ",8); u32(16);
    u32(0x10003); u32(sr); u32(4*sr); u32(0x200004); // mono IEEE float32, little-endian
    f.write("data",4); u32(bytes);
    f.write(reinterpret_cast<const char*>(audio.data()),bytes);
    check(bool(f),"writing WAV");
}

template<class Render>
Audio proof(const Path &dir, const char *name, Render render, int repeats) {
    auto call = [&] {
        float *data = nullptr;
        int32_t n = 0;
        int status = render(&data,&n);
        check(!status && data && n > 0,name ? name : "render");
        return std::make_pair(std::unique_ptr<float,decltype(&tt_free)>(data,tt_free),n);
    };
    auto [first,n] = call();
    Audio x(first.get(),first.get()+n);
    double peak = 0;
    for (float sample : x) {
        check(std::isfinite(sample),"nonfinite audio");
        peak = std::max(peak,std::abs(double(sample)));
    }
    check(peak < .95 && std::abs(peak-.89) < .00001,"peak");
    auto [second,m] = call();
    check(n == m && !std::memcmp(first.get(),second.get(),n*sizeof(float)),"nondeterministic audio");
    if (name) {
        save(dir/(std::string(name)+".wav"),x);
        auto start = std::chrono::steady_clock::now();
        for (int i=0; i<repeats; ++i) call();
        auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
        std::cout << std::fixed << std::setprecision(3) << name << " " << n/double(sr) << " s "
                  << elapsed.count()/repeats << " ms\n";
    }
    return x;
}

void parity(const Path &dir) {
    std::string json = read(dir/"klatt_pt.json"), ref = read(dir/"klatt_pt.f64");
    auto x = proof(dir,"klatt_parity_pt",[&](float **y,int32_t *n) {
        return tt_render_voice(json.c_str(),nullptr,nullptr,nullptr,0,sr,y,n);
    },10);
    check(ref.size() == x.size()*sizeof(double),"length mismatch");
    double xx=0, yy=0, xy=0, sx=0, sy=0, n=double(x.size());
    for (size_t i=0; i<x.size(); ++i) {
        double a = x[i], b;
        std::memcpy(&b,ref.data()+i*sizeof(double),sizeof(double));
        xx += a*a; yy += b*b; xy += a*b; sx += a; sy += b;
    }
    double corr = (xy-sx*sy/n)/std::sqrt((xx-sx*sx/n)*(yy-sy*sy/n));
    std::cout << x.size() << " samples, correlation " << std::setprecision(14) << corr << "\n";
    check(corr > .99,"Klatt correlation");
    float *data = nullptr;
    int32_t count = 0;
    check(tt_render_voice(R"({"speech":[{"frames":{"f0":[120]}}]})",nullptr,nullptr,nullptr,0,sr,&data,&count)
          == 1 && *tt_last_error(),"missing frame tracks");
    check(tt_render_voice(R"({"chips":[{}]})",nullptr,nullptr,nullptr,0,sr,&data,&count)
          == 4 && *tt_last_error(),"unsupported layer status");
    for (const char *bad : {
        R"({"syllables":[{"start":-0.5,"dur":0.1,"source":"sine","pitch":[[0,220]]}]})",
        R"({"speech":[{"start":-0.5,"frames":{"f0":[120]}}]})",
        R"({"spoken":[{"start":-0.5,"bank":"missing/bank","pieces":[]}]})",
        R"({"modal":[{"start":-0.5,"dur":0.1,"modes":[[440,0.1,1]]}]})",
        R"({"noise":[{"start":-0.5,"dur":0.1,"freq":[[0,500]]}]})",
        R"({"scatter":[{"start":-0.5,"dur":0.1,"rate":[[0,5],[1,5]]}]})",
        R"({"syllables":[{"start":1000.0,"dur":0.1,"source":"sine","pitch":[[0,220]]}]})",
        R"({"modal":[{"start":1000.0,"dur":0.1,"modes":[[440,0.1,1]]}]})",
        R"({"noise":[{"start":1000.0,"dur":0.1,"freq":[[0,500]]}]})",
        R"({"scatter":[{"start":1000.0,"dur":0.1,"rate":[[0,5],[1,5]]}]})",
    }) {
        check(tt_render_voice(bad,nullptr,nullptr,nullptr,0,sr,&data,&count) == 1 && *tt_last_error(),
              "invalid layer timeline accepted");
    }
    check(tt_render_voice(R"({"modal":[{"start":0.05,"dur":0.1,"modes":[[440,0.1,1]]}]})",
                          nullptr,nullptr,nullptr,0,sr,&data,&count) == 0 && data && count > 0,
          "valid modal start rejected");
    tt_free(data);
}

void babble(const Path &dir) {
    auto test = [&](const char *name, const char *j) {
        return proof(dir,name,[&](float **y,int32_t *n){return tt_render_babble(j,sr,y,n);},100);
    };
    test("babble_tavern_dwarf_alegria",
         R"({"text":"Saúde, viajante!","lang":"pt","emotion":"alegria","seed":7,"speaker":{"pitch":95,"tract":0.95,"rough":0.32,"sub":0.18,"tilt":2600}})");
    test("babble_goblin_raiva",
         R"({"text":"Me dá o ouro!","lang":"pt","emotion":"raiva","seed":12,"speaker":{"pitch":235,"tract":1.22,"rough":0.35}})");
    test("babble_elf_tristeza",
         R"({"text":"I miss the forest…","lang":"en","emotion":"tristeza","speaker":{"pitch":195,"tract":1.12,"breath":0.14}})");
    test("babble_automaton_neutro",
         R"({"text":"Watch the gate!","lang":"en","emotion":"neutro","speaker":{"pitch":110,"crush":0.45,"range":0.25}})");
    test("babble_tavern_mumble",
         R"({"text":"Saúde, viajante! Tem ouro?","style":"mumble","lang":"pt","emotion":"neutro"})");
    auto base = test(nullptr,R"({"text":"Tem ouro?"})");
    check(test(nullptr,R"({"text":"Sa\u00fade!"})") == test(nullptr,R"({"text":"Saúde!"})"),"UTF-8 decoding");
    check(base != test(nullptr,R"({"text":"Tem ouro?","seed":18446744073709551615})"),"seed diversity");
    check(base != test(nullptr,R"({"text":"Tem ouro!"})"),"intonation");
    check(base != test(nullptr,R"({"text":"Tem ouro?","emotion":"happy"})"),"emotion");
    check(base == test(nullptr,R"({"text":"Tem ouro?","emotion":"happy","intensity":0})"),"neutral intensity");
    check(base.size() > test(nullptr,R"({"text":"Tem ouro?","style":"animalese"})").size(),"animalese rate");
    for (auto j : {"{}", "[]", "{\"text\":\"!\"}", R"({"text":"a","lang":"fr"})", R"({"text":"a","style":"x"})",
                   R"({"text":"x","seed":18446744073709551616})", R"({"text":"x","emotion":"bad"})",
                   R"({"text":"x","speaker":{"rate":0}})",R"({"text":"x","intensity":1.1})"}) {
        float *p = nullptr;
        int32_t n = 1;
        check(tt_render_babble(j,sr,&p,&n) && *tt_last_error() && !p && !n,"invalid babble accepted");
    }
    // Retro styles follow the same tt_render_babble contract (default lang="pt", intensity=0.8, reject invalid lang).
    for (const std::string style : {"retro_jrpg", "celeste", "banjo", "animalese_retro"}) {
        const std::string def_lang = R"({"text":"Saúde, viajante!","style":")" + style + R"("})";
        const std::string exp_pt = R"({"text":"Saúde, viajante!","lang":"pt","style":")" + style + R"("})";
        const std::string exp_en = R"({"text":"Saúde, viajante!","lang":"en","style":")" + style + R"("})";
        const auto v_def = test(nullptr, def_lang.c_str());
        const auto v_pt = test(nullptr, exp_pt.c_str());
        const auto v_en = test(nullptr, exp_en.c_str());
        check(v_def == v_pt, "retro default lang must match explicit pt");
        check(v_pt != v_en, "retro en must differ from pt");
        const std::string def_int = R"({"text":"Saúde, viajante!","emotion":"alegria","style":")" + style + R"("})";
        const std::string exp_int = R"({"text":"Saúde, viajante!","emotion":"alegria","intensity":0.8,"style":")" + style + R"("})";
        check(test(nullptr, def_int.c_str()) == test(nullptr, exp_int.c_str()), "retro default intensity must be 0.8");
    }
    for (auto j : {R"({"text":"a","lang":"fr","style":"retro_jrpg"})",
                   R"({"text":"a","lang":"pr","style":"celeste"})",
                   R"({"text":"a","lang":"es","style":"banjo"})",
                   R"({"text":"a","lang":"de","style":"animalese_retro"})",
                   R"({"text":"!","style":"retro_jrpg"})",
                   R"({"text":"x","emotion":"bad","style":"retro_jrpg"})",
                   R"({"text":"x","intensity":1.1,"style":"retro_jrpg"})",
                   R"({"text":"x","speaker":{"rate":0},"style":"retro_jrpg"})"}) {
        float *p = nullptr;
        int32_t n = 1;
        check(tt_render_babble(j,sr,&p,&n) && *tt_last_error() && !p && !n,"invalid retro babble accepted");
    }
}

void barks(const Path &dir) {
    auto bytes = read(dir/"barks.tbb");
    auto data = reinterpret_cast<const uint8_t*>(bytes.data());
    int32_t size = int32_t(bytes.size());
    for (int n : {0,4,8,size-1})
        check(!tt_barks_load_memory(data,n) && *tt_last_error(),"truncation");
    check(!tt_barks_load_memory(nullptr,size) && *tt_last_error(),"null bank");
    std::unique_ptr<tt_barks,decltype(&tt_barks_free)> bank(tt_barks_load_memory(data,size),tt_barks_free);
    check(bank && tt_barks_count(bank.get()) == 183,"bank count");
    auto pos = bytes.rfind("\"start\":");
    check(pos != std::string::npos,"bank fixture");
    bytes[pos+8] = '9';
    check(!tt_barks_load_memory(data,size) && *tt_last_error(),"invalid start");
    std::fill(bytes.begin(),bytes.end(),0);
    auto test = [&](const char *name,const char *json) {
        return proof(dir,name,[&](float **y,int32_t *n){ return tt_render_bark(bank.get(),json,sr,y,n); },3);
    };
    auto attack = test("bark_hero_attack_tactics",R"({"kind":"attack","style":"tactics"})");
    test("bark_hero_hurt_gasp",R"({"kind":"hurt","style":"gasp"})");
    test("bark_tavern_laugh",R"({"kind":"laugh","style":"grunt"})");
    test("bark_guard_hmm",R"({"kind":"hmm","style":"tactics"})");
    check(attack != test(nullptr,R"({"kind":"attack","style":"tactics","take":1})"),"take diversity");
    test(nullptr,R"({"kind":"attack_big","style":"kiai","seed":18,"speaker":{"drive":2.5,"crush":0.2}})");
    for (auto j : {"{","{}", R"({"kind":"xyz"})",R"({"kind":"hurt","style":"unknown"})",
                   R"({"kind":"attack","speaker":{"pitch":-1}})",R"({"kind":"hurt","take":1.5})"}) {
        float *p = nullptr;
        int32_t n = 1;
        check(tt_render_bark(bank.get(),j,sr,&p,&n) && *tt_last_error() && !p && !n,"invalid bark accepted");
    }
}
}  // namespace

int main(int argc, char **argv) try {
    check(argc == 2,"pass the voice_samples directory");
    parity(argv[1]);
    babble(argv[1]);
    barks(argv[1]);
    std::cout << "PASS\n";
} catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
}
