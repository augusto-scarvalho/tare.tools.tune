// TBB1 loader and speech/emote.py candidate ranking.
#include "barks.hpp"
#include "rng.hpp"
#include "speaker.hpp"
#include "tare_tune.h"
#include "vocoder.hpp"
#include <cstring>
#include <map>
#include <memory>

namespace tune {
namespace {
using Str = std::string_view;
constexpr Str emotes[] = {"attack","attack_big","hurt","hurt_big","death","jump","cheer",
    "tired","laugh","giggle","chuckle","sigh","gasp","surprise","hmm","huh","yes","no","relief","angry"};

bool effort(Str kind) { return std::find(emotes,emotes+7,kind) != emotes+7; }
void check_kind(Str kind) {
    require(std::find(std::begin(emotes),std::end(emotes),kind) != std::end(emotes),"unknown emote");
}

uint32_t little(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}

int field(const Json &j, const char *name, int min, int max) {
    const Json *v = j.get(name);
    require(v && v->integer && v->num >= min && v->num <= max, "invalid TBB1 integer field");
    return int(v->num);
}

std::string performer(const Bark &b) {
    std::string clip = b.name.substr(b.name.rfind('/')+1);
    require(!clip.empty(),"missing clip name");
    if (b.voice == "yell") return "yell"+clip.substr(0,1);
    return clip.find_first_not_of("0123456789") == std::string::npos ? b.voice+"/"+clip : b.voice;
}

void load(tt_barks &bank, const uint8_t *data, int32_t size) {
    require(data && size >= 8 && !std::memcmp(data,"TBB1",4),"missing TBB1 magic");
    uint32_t bytes = little(data+4);
    require(bytes && bytes <= uint32_t(size-8) && bytes <= 4*1024*1024,"invalid TBB1 header size");
    auto header = Json::parse(Str(reinterpret_cast<const char *>(data+8),bytes));
    field(header,"version",1,1);
    field(header,"bands",32,32);
    field(header,"ap_bands",AP_BANDS,AP_BANDS);
    const int n = field(header,"total_frames",1,10000000);
    require(8+bytes+41ull*n == uint64_t(size),"invalid TBB1 payload size");
    const auto &clips = header.list("clips");
    require(!clips.empty(),"empty TBB1 bank");
    for (auto &j : clips) {
        Bark b{label(j,"name"),label(j,"kind"),label(j,"voice"),{},
               number(j,"tract",0,.25,3),number(j,"pitch",-1,0,4000),
               field(j,"start",0,n-1),field(j,"frames",1,std::min(n,4000))};
        check_kind(b.kind);
        require(b.tract && b.pitch >= 0 && b.frames <= n-b.start,"invalid TBB1 clip");
        b.performer = performer(b);
        bank.clips.push_back(std::move(b));
    }
    const uint8_t *p = data+8+bytes;
    bank.f0.resize(n);
    for (float &hz : bank.f0) {
        uint32_t bits = little(p);
        std::memcpy(&hz,&bits,4);
        require(hz == 0 || (hz >= 10 && hz <= 4000), "invalid TBB1 pitch");
        p += 4;
    }
    bank.env.assign(p,p+32*n);
    bank.ap.assign(p+32*n,p+37*n);
}

struct Style {
    Str name;
    double pitch, warp, stretch, breath, tilt, swing;
    Str likes1, likes2;
    double bonus1, bonus2;
    double length(Str kind) const {
        if (name == "gasp") {
            if (kind == "hurt") return .42;
            if (kind == "hurt_big") return .55;
            if (kind == "death") return .75;
        } else if (name == "kiai") {
            if (kind == "attack") return .6;
            if (kind == "attack_big") return 1;
            if (kind == "hurt") return .7;
            if (kind == "hurt_big") return .9;
        }
        return 0;
    }
};
constexpr Style styles[] = {
    {"grunt",0,1,.92,.08,0,1,"adventurer","yell",.15,.08},
    {"anime",1,1.04,1,-.25,1,1.15,"cute","adventurer",.15,.05},
    {"tactics",-1,.98,.88,0,-.8,.85,"mature","adventurer",.12,.08},
    {"mmo",.5,1,1.12,0,.5,1.1,"yell","adventurer",.15,.05},
    {"gasp",-1,1,1,.1,-1,1.5,"mature","adventurer",.1,.05},
    {"kiai",0,1,1,.08,-.3,1,"adventurer","yell",.05,.05}
};
struct Kin { Str kind, related; double stretch, semis; };
constexpr Kin kin[] = {
    {"attack_big","attack",1.5,1},{"hurt_big","hurt",1.4,1},{"giggle","laugh",.75,4},
    {"chuckle","laugh",.8,-2},{"tired","sigh",1,0},{"relief","sigh",.8,2}
};

double shout_pitch(double pitch, double tract, double e) {
    return std::pow(pitch,1-e)*std::pow(std::max(420*std::pow(tract,1.8),pitch*1.3),e);
}

double pitch_ratio(const Speaker &s, const Bark &b, Str kind, const Style &st) {
    constexpr double tr[] = {1,1.1,1.15,1.27}, hz[] = {115,190,210,260};
    double own = interp(b.tract,tr,hz,4);
    if (!effort(kind)) return s.pitch/own;
    double jump = kind == "jump" ? .65 : 1;
    return shout_pitch(s.pitch,s.tract,(st.name == "gasp" ? .4 : .85)*jump) / shout_pitch(own,b.tract,.85*jump);
}

double fit(const Speaker &s, const Bark &b, Str kind, const Style &st) {
    double bonus = b.voice == st.likes1 ? st.bonus1 : b.voice == st.likes2 ? st.bonus2 : 0;
    return std::abs(std::log(pitch_ratio(s,b,kind,st)))+3*std::abs(std::log(s.tract/b.tract))-bonus;
}

Str own_performer(const tt_barks &bank, const Speaker &s, const Style &st) {
    struct Score { double cost = 0; int count = 0, kinds = 0; };
    std::map<Str,Score> scores;
    for (auto &b : bank.clips) if (b.kind == "attack" || b.kind == "hurt") {
        auto &score = scores[b.performer];
        score.cost += fit(s,b,b.kind,st);
        ++score.count;
        score.kinds |= b.kind == "attack" ? 1 : 2;
    }
    Str own;
    double best = 1e30;
    for (auto &[name,score] : scores) if (score.kinds == 3 && score.cost/score.count < best) {
        best = score.cost/score.count;
        own = name;
    }
    return own;
}

struct Candidate { double cost; const Bark *clip; double stretch, semis; };
Candidate select_clip(const tt_barks &bank, const Speaker &s, Str kind, const Style &st, double pick) {
    Kin alt{};
    for (auto k : kin) if (k.kind == kind) alt = k;
    Str own = own_performer(bank,s,st);
    std::vector<Candidate> pool;
    for (auto &b : bank.clips) {
        if (b.kind != kind && b.kind != alt.related) continue;
        double cost = fit(s,b,kind,st) + (b.performer == own ? 0 : .6);
        double stretch = b.kind == kind ? 1 : alt.stretch;
        if (st.name == "tactics") cost += .2*b.duration();
        if (st.name == "kiai" && st.length(kind))
            cost += .5*std::abs(std::log(b.duration()*stretch/st.length(kind)));
        if (b.kind != kind) cost += .25+std::abs(alt.semis)/24;
        pool.push_back({cost,&b,stretch,b.kind == kind ? 0 : alt.semis});
    }
    require(!pool.empty(),"no matching bark clip");
    std::sort(pool.begin(),pool.end(),[](const auto &a,const auto &b) {
        return a.cost == b.cost ? a.clip->name < b.clip->name : a.cost < b.cost;
    });
    size_t n = 1;
    while (n < 4 && n < pool.size() && pool[n].cost <= pool[0].cost+.25) ++n;
    return pool[size_t(pick*n)];
}

// Match repr(Speaker(...)) in the Python take key. The optional seed adds a new
// variation without changing take selection for the default seed.
std::string speaker_key(const Speaker &s, const Json &params) {
    std::string out = "Speaker(";
    auto obj = params.get("speaker");
    auto add = [&](const char *name, double value) {
        char buf[64];
        auto end = std::to_chars(buf,buf+64,value,std::chars_format::general).ptr;
        out += name;
        out += '=';
        out.append(buf,end);
        const auto v = obj ? obj->get(name) : nullptr;
        if ((!v || !v->integer) && value == std::floor(value)) out += ".0";
        out += ", ";
    };
    add("pitch",s.pitch); add("tract",s.tract); add("range",s.range); add("rate",s.rate);
    add("breath",s.breath); add("whisper",s.whisper); add("tilt",s.tilt); add("jitter",s.jitter);
    add("rough",s.rough); add("sub",s.sub); add("crush",s.crush); add("drive",s.drive);
    return out+"space=0.0, name='', engine='formant', bank='')";
}

std::vector<double> bark(const tt_barks &bank, const Json &j, const Speaker &s, uint64_t seed, int sr) {
    auto kind = label(j,"kind"), style = label(j,"style","grunt");
    check_kind(kind);
    auto it = std::find_if(std::begin(styles),std::end(styles),[&](const Style &st){ return st.name == style; });
    require(it != std::end(styles),"unknown bark style");
    auto st = *it;
    if (style == "kiai" && (kind == "hurt" || kind == "hurt_big")) {
        st.tilt = -1.5;
        st.breath = .15;
    }
    double more = number(j,"intensity",.7,0,1)-.7;
    uint64_t k = key("emote",kind,style,speaker_key(s,j),seed_of(j,"take"));
    if (seed) k = fold(k,seed);
    auto u = [k](Str part) { return uniform(key(k,part)); };
    auto choice = select_clip(bank,s,kind,st,u("pick"));
    const Bark &b = *choice.clip;
    bool shout = effort(kind);
    double semis = choice.semis+st.pitch+(shout ? 3 : 1.5)*more+1.2*(u("pitch")-.5);
    double pitch = b.pitch ? std::clamp(pitch_ratio(s,b,kind,st)*std::exp2(semis/12),.4,2.5) : 1;
    double warp = std::clamp(s.tract/b.tract*st.warp,.75,1.35);
    double stretch = choice.stretch*st.stretch*(1+(shout ? .3 : .2)*more)*(.94+.12*u("stretch"));
    if (double target = st.length(kind)) {
        double most = style == "kiai" ? 1.1/choice.stretch : 2;
        stretch *= std::clamp(target/(b.duration()*choice.stretch),std::min(.5,most),most);
    }
    stretch /= std::sqrt(s.rate);
    double breath = st.breath+1.5*std::max(s.breath-.05,0.)-(shout ? .2*more : 0);
    if (s.whisper) breath = std::max(breath,s.whisper);
    double tilt = st.tilt+(shout ? 2 : 1)*more+3*std::log2(s.tilt/3000);
    auto rounded = [](double v) { return std::nearbyint(v*1e4)/1e4; };
    double swing = rounded(st.swing*std::pow(s.range,.7));
    pitch = rounded(pitch);
    Clip clip;
    clip.bands = 32;
    clip.pitch = b.pitch;
    clip.f0.assign(bank.f0.begin()+b.start,bank.f0.begin()+b.start+b.frames);
    // Bound the vocoder's pulse spacing and noise allocation even for a malformed bank.
    for (double f : clip.f0) if (f > 0) {
        double moved = pitch*(b.pitch ? b.pitch*std::pow(f/b.pitch,swing) : f);
        require(moved >= 2 && moved <= sr/2., "bark pitch out of range");
    }
    clip.env.resize(b.frames*32);
    clip.ap.resize(b.frames*AP_BANDS);
    for (size_t i=0; i<clip.env.size(); ++i) clip.env[i] = ENV_FLOOR+.5*bank.env[b.start*32+i];
    for (size_t i=0; i<clip.ap.size(); ++i) clip.ap[i] = bank.ap[b.start*AP_BANDS+i]/255.;
    auto audio = synthesize(clip,sr,pitch,rounded(warp),rounded(stretch),rounded(std::clamp(breath,-1.,1.)),
                      std::nearbyint(tilt*1000)/1000,swing,key(k&uint64_t(0xffffffff),"vocoded",0),s.rough,s.sub);
    voice_highpass(audio,sr);
    return audio;
}
}  // namespace
}  // namespace tune

extern "C" {
tt_barks *tt_barks_load_memory(const uint8_t *data, int32_t size) {
    tune::last_error.clear();
    try {
        auto bank = std::make_unique<tt_barks>();
        tune::load(*bank,data,size);
        return bank.release();
    } catch (const std::exception &e) {
        tune::last_error = e.what();
        return nullptr;
    }
}
void tt_barks_free(tt_barks *bank) { delete bank; }

int32_t tt_barks_count(const tt_barks *bank) {
    if (!bank) {
        tune::last_error = "missing bark bank";
        return 0;
    }
    tune::last_error.clear();
    return int32_t(bank->clips.size());
}

int32_t tt_render_bark(const tt_barks *bank, const char *json, int32_t sr, float **out, int32_t *count) {
    return tune::render_compact(json,sr,out,count,[bank,sr](const tune::Json &j, const tune::Speaker &s, uint64_t seed) {
        tune::require(bank,"missing bark bank");
        return tune::bark(*bank,j,s,seed,sr);
    });
}
}  // extern "C"
