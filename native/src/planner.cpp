// Native counterpart of speech/concat.py. All mutable search state is local to the line.
#include "planner.hpp"
#include "emotion.hpp"
#include "g2p.hpp"
#include "rng.hpp"
#include "vocoder.hpp"
#include <array>
#include <limits>

namespace tune {
using g2p::one;
using g2p::vowel;
using std::map;
using std::pair;
using std::string;
using std::vector;

bool nucleus(const string &s) {
    return one(s, {"a", "6", "e", "E", "i", "I", "o", "O", "u", "U", "6~", "e~", "i~", "o~", "u~"});
}

vector<Phrase> transcribe(const string &text, const string &lang, bool accent) {
    using namespace g2p;
    bool en = lang == "en";
    require(en || lang == "pt", "unknown language");
    require(text.size() <= 4096, "text too long");
    Word input = normalize(text, en);
    vector<Phrase> result;
    vector<Word> words;
    int syllable = 0;
    auto flush = [&](string kind) {
        if (words.empty()) return;
        static const std::set<Word> wh_en = {U"how", U"what", U"when", U"where", U"which", U"who", U"why"};
        bool wh = en ? wh_en.count(words[0])
                     : WH_WORDS.count(words[0]) || (words.size() > 1 && WH_PAIRS.count(words[0] + U" " + words[1]));
        vector<Target> line;
        for (auto &w : words) {
            auto phones = en ? english(w) : portuguese(w, words.size() > 1 && CLITICS.count(w));
            if (phones.empty()) continue;
            if (!en && !line.empty() && nucleus(phones.front().sym)) {
                auto &s = line.back().sym;
                if (s == "s") s = "z";
                if (s == "R") s = "r";
            }
            phones.front().flags |= 1;
            phones.back().flags |= 2;
            for (auto &p : phones) p.syllable += syllable;
            syllable = phones.back().syllable + 1;
            line.insert(line.end(), phones.begin(), phones.end());
        }
        if (!line.empty()) result.push_back({kind, wh, !en && accent ? accent_pt(line) : std::move(line)});
        words.clear();
    };
    auto letter = [&](char32_t c) { return (c >= 'a' && c <= 'z') || (!en && in(c, U"çáéíóúâêôãõàü")); };
    for (size_t i = 0; i < input.size();) {
        size_t a = i;
        auto c = input[i++];
        if (letter(c)) {
            while (letter(input[i])) ++i;
            words.push_back(input.substr(a, i - a));
        } else if (in(c, U",;:"))
            flush(",");
        else if (in(c, U"?!.…")) {
            while (in(input[i], U"?!.…")) ++i;
            auto marks = input.substr(a, i - a);
            auto has = [&](char32_t mark) { return marks.find(mark) != Word::npos; };
            flush(has('?') && has('!')                                            ? "?!"
                  : has(U'…') || std::count(marks.begin(), marks.end(), '.') >= 2 ? "…"
                                                                                  : string(1, char(c)));
        }
    }
    flush(".");
    require(!result.empty(), "nothing to say");
    return result;
}

namespace {
string klass(const string &s) {
    if (vowel(s)) return "vowel";
    if (one(s, {"p", "b", "t", "d", "k", "g"})) return "stop";
    if (one(s, {"tS", "dZ"})) return "affricate";
    if (one(s, {"m", "n", "N", "J"})) return "nasal";
    if (one(s, {"l", "L", "r"})) return "liquid";
    if (one(s, {"j", "w"})) return "glide";
    return s == "_" ? "pause" : "fric";
}

constexpr double INF = std::numeric_limits<double>::infinity();
double substitution(const string &a, const string &b) {
    if (a == b) return 0;
    double best = INF;
    auto group = [&](double cost, std::initializer_list<std::string_view> members) {
        if (one(a, members) && one(b, members)) best = std::min(best, cost);
    };
    group(.3, {"a", "6"});
    group(1.5, {"e", "E"});
    group(1.5, {"o", "O"});
    group(.35, {"i", "I", "j"});
    group(.35, {"u", "U", "w"});
    group(.1, {"U", "w"});
    group(.15, {"I", "j"});
    group(.6, {"6~", "a", "6"});
    group(.6, {"e~", "e", "E"});
    group(.6, {"i~", "i", "j~", "j"});
    group(.6, {"o~", "o", "O"});
    group(.6, {"u~", "u", "U", "w~", "w"});
    group(.7, {"m", "n", "N", "J"});
    group(.4, {"6", "@"});
    group(.3, {"R", "h", "x"});
    group(.5, {"l", "L"});
    group(.6, {"J", "j~"});
    group(1.5, {"N", "w~", "j~"});
    return best;
}

struct Source {
    int start, end, utt, id;
    bool stress;
    double log_duration, log_pitch, voiced;
};
using Model = map<string, double>;
using Features = std::initializer_list<pair<string, double>>;
double predict(const Model &m, Features features) {
    double y = m.at("");
    for (auto &[name, x] : features)
        if (auto it = m.find(name); it != m.end()) y += it->second * x;
    return y;
}

Model regression(const Json *j, int column = -1) {
    Model m;
    if (!j || j->kind == Json::NUL) return m;
    auto &names = j->list("names"), &coef = j->list("coef");
    require(coef.size() == names.size() + 1, "invalid regression shape");
    for (size_t k = 0; k < coef.size(); ++k) {
        if (k < names.size()) require(names[k].kind == Json::STR && !names[k].str.empty(), "invalid feature");
        if (column >= 0) require(coef[k].arr.size() == 2, "expected paired intonation coefficients");
        auto &c = column < 0 ? coef[k] : coef[k].arr[column];
        require(c.kind == Json::NUM && std::abs(c.num) < 100, "invalid coefficient");
        m[k < names.size() ? names[k].str : ""] = c.num;
    }
    return m;
}
} // namespace

struct PlanIndex {
    string lang, accent;
    double pitch, tract;
    bool real = false;
    map<string, double> kinds;
    Model durations, start, end;
    vector<Source> phones;
    vector<uint8_t> mid_env;
    map<string, int> symbols;
    map<pair<int, int>, vector<int>> pairs;
    vector<vector<int>> by_sym;

    PlanIndex(const tt_bank &b, const Json &j) {
        lang = label(j, "lang");
        accent = j.text("accent", lang.c_str());
        pitch = number(j, "pitch", 120, 20, 2000);
        tract = number(j, "tract", 1, .25, 3);
        require(j.number("bands", 0) == b.bands, "bank band mismatch");
        durations = regression(j.get("durations"));
        start = regression(j.get("intonation"), 0);
        end = regression(j.get("intonation"), 1);
        if (auto r = j.get("real_prosody")) real = r->num != 0;
        if (auto k = j.get("kinds"))
            for (auto &[name, n] : k->obj) kinds[name] = n.num;
        auto &rows = j.list("phones");
        require(rows.size() >= 2 && rows.size() <= b.frames(), "invalid phone count");
        phones.reserve(rows.size());
        mid_env.reserve(rows.size() * b.bands);
        for (auto &row : rows) {
            auto &v = row.arr;
            require(v.size() == 6 && v[0].kind == Json::STR && !v[0].str.empty(), "invalid phone");
            for (int i = 1; i < 6; ++i)
                require(v[i].integer && v[i].num >= 0 && v[i].num <= INT32_MAX, "invalid phone fields");
            int a = int(v[1].num), e = int(v[2].num), utt = int(v[4].num), k = int(phones.size());
            require(a < e && e <= int(b.frames()) && (!k || phones.back().end <= a), "invalid phone bounds");
            auto [it, added] = symbols.emplace(v[0].str, int(symbols.size()));
            if (added) by_sym.emplace_back();
            int id = it->second;
            by_sym[id].push_back(k);
            if (k && phones.back().utt == utt) pairs[{phones.back().id, id}].push_back(k - 1);
            double sum = 0;
            int count = 0;
            for (int t = a; t < e; ++t)
                if (b.f0[t] > 0) {
                    sum += b.f0[t];
                    ++count;
                }
            phones.push_back({a, e, utt, id, v[3].num > 0, std::log((e - a) * .005),
                              count ? std::log2(sum / count) : 0, double(count) / (e - a)});
            auto mid = b.env.begin() + (a + size_t(e - a) / 2) * b.bands;
            mid_env.insert(mid_env.end(), mid, mid + b.bands);
        }
    }
};

namespace {
struct Match {
    vector<double> cost;
    vector<int> allowed;
    double log_duration, log_pitch;
    bool vowel, sonorant, pause;
    Match(const PlanIndex &b, const Target &p, double pitch) : cost(b.symbols.size()) {
        for (auto &[sym, id] : b.symbols)
            if (std::isfinite(cost[id] = substitution(p.sym, sym))) allowed.push_back(id);
        require(!allowed.empty(), "unsupported phone in bank");
        vowel = g2p::vowel(p.sym);
        sonorant = vowel || one(p.sym, {"j", "w", "m", "n", "N", "J", "l", "L", "r"});
        pause = p.sym == "_";
        log_duration = std::log(std::max(.01, p.seconds));
        log_pitch = (vowel || g2p::voiced(p.sym)) ? std::log2(pitch) : 0;
    }
    double score(const Source &v, bool stress) const {
        double result = cost[v.id] + .15 * std::abs(v.log_duration - log_duration);
        if (vowel && stress != v.stress) result += .15;
        if (log_pitch && v.log_pitch) result += .5 * std::abs(log_pitch - v.log_pitch);
        return result + 2 * (sonorant ? 1 - v.voiced : pause ? v.voiced : 0);
    }
};

struct Candidate {
    double cost;
    int left, right, back = -1;
    bool operator<(const Candidate &b) const {
        return std::tie(cost, left, right) < std::tie(b.cost, b.left, b.right);
    }
};
using Column = vector<Candidate>;

Column candidates(const PlanIndex &b, const vector<Target> &seq, const vector<Match> &m, int i) {
    Column options;
    auto &p = b.phones;
    auto &a = m[i], &c = m[i + 1];
    for (int l : a.allowed)
        for (int r : c.allowed) {
            auto it = b.pairs.find({l, r});
            if (it == b.pairs.end()) continue;
            for (int k : it->second) {
                double cost = a.score(p[k], seq[i].stress) + c.score(p[k + 1], seq[i + 1].stress);
                if (i && k) cost += .1 * std::min(1., m[i - 1].cost[p[k - 1].id]);
                if (i + 2 < int(m.size()) && k + 2 < int(p.size()))
                    cost += .1 * std::min(1., m[i + 2].cost[p[k + 2].id]);
                options.push_back({cost, k, k + 1});
            }
        }
    if (options.empty()) { // no contiguous recording, combine the six closest halves on each side
        auto halves = [&](const Match &x) {
            vector<pair<double, int>> h;
            for (int id : x.allowed) {
                auto &indices = b.by_sym[id];
                for (size_t k = 0; k < std::min<size_t>(indices.size(), 6); ++k)
                    h.emplace_back(x.cost[id], indices[k]);
            }
            std::sort(h.begin(), h.end());
            if (h.size() > 6) h.resize(6);
            return h;
        };
        auto right = halves(c);
        for (auto [cl, l] : halves(a))
            for (auto [cr, r] : right) options.push_back({1 + cl + cr, l, r});
    }
    size_t n = std::min<size_t>(options.size(), 25);
    std::partial_sort(options.begin(), options.begin() + n, options.end());
    options.resize(n);
    return options;
}

double distance(const vector<uint8_t> &env, int bands, int a, int b) {
    const auto *x = &env[size_t(a) * bands], *y = &env[size_t(b) * bands];
    int d = 0;
    for (int k = 0; k < bands; ++k) d += std::abs(int(x[k]) - y[k]);
    return d / (20. * bands); // 0.5 dB steps, mean absolute distance / 10 dB
}

void advance(const PlanIndex &b, int bands, const Column &prev, Column &cur, const string &sym) {
    static const Model weights = {{"vowel", 3}, {"glide", 2},      {"liquid", 1.5}, {"nasal", 1},
                                  {"fric", .4}, {"affricate", .4}, {"stop", .2},    {"pause", .05}};
    double weight = weights.at(klass(sym));
    for (auto &c : cur) {
        double best = INF;
        for (int j = 0; j < int(prev.size()); ++j) {
            int x = prev[j].right, y = c.left;
            double acc = prev[j].cost;
            if (x != y) {
                double f = b.phones[x].log_pitch, g = b.phones[y].log_pitch;
                acc += weight * (.2 + distance(b.mid_env, bands, x, y) + (f && g ? .5 * std::abs(f - g) : 0));
            }
            if (acc < best) {
                best = acc;
                c.back = j;
            }
        }
        c.cost += best;
    }
}

// Optimal coupling: search the middle half of both recordings for the least audible cut.
pair<double, double> couple(const tt_bank &b, const Source &a, const Source &c) {
    if (&a == &c) {
        double mid = a.start + .5 * (a.end - a.start);
        return {mid, mid};
    }
    auto bounds = [](const Source &p) {
        int len = p.end - p.start, lo = p.start + len / 4;
        return pair<int, int>{lo, std::max(lo + 1, p.start + int(.75 * len))};
    };
    auto [x0, x1] = bounds(a);
    auto [y0, y1] = bounds(c);
    double best = INF;
    pair<double, double> cut;
    for (int x = x0; x < x1; ++x)
        for (int y = y0; y < y1; ++y) {
            double d = distance(b.env, b.bands, x, y);
            if (d < best) {
                best = d;
                cut = {x, y};
            }
        }
    return cut;
}
} // namespace

SpokenPlan select_units(const tt_bank &bank, Track track, const Speaker &s, uint64_t seed, bool singing) {
    const auto &b = *bank.plan;
    auto &seq = track.phones;
    int n = int(seq.size()), frame = 0;
    require(n >= 2, "too few phones");
    vector<Match> matches;
    for (auto &p : seq) {
        matches.emplace_back(b, p, track.f0.at(frame + p.frames / 2));
        frame += p.frames;
    }
    vector<Column> lattice;
    lattice.reserve(n - 1);
    for (int i = 0; i < n - 1; ++i) {
        lattice.push_back(candidates(b, seq, matches, i));
        if (i) advance(b, bank.bands, lattice[i - 1], lattice[i], seq[i].sym);
    }
    auto &last = lattice.back();
    int k = int(std::min_element(last.begin(), last.end()) - last.begin());
    vector<Candidate> path(n - 1);
    for (int i = n - 2; i >= 0; --i) {
        path[i] = lattice[i][k];
        k = path[i].back;
    }
    SpokenPlan plan;
    plan.f0 = std::move(track.f0);
    plan.seed = seed;
    plan.warp = std::clamp(s.tract / b.tract, .82, 1.25);
    double raw_breath = std::max(1.5 * (s.breath - .05), s.whisper ? s.whisper : -1.);
    // Keep a gentle natural breathiness floor on non-whispered speech/singing so the
    // minimum-phase vocoder never hardens into metallic insect-like buzzing.
    plan.breath = std::clamp(s.whisper > 0 ? raw_breath : std::max(.05, raw_breath), -1., 1.);
    plan.tilt = std::clamp(3 * std::log2(s.tilt / 3000), -3.0, 1.2);
    plan.rough = s.rough;
    plan.sub = s.sub;
    auto piece = [&](double a, double e, int frames) {
        if (frames > 0) plan.pieces.insert(plan.pieces.end(), {a, e, double(frames)});
    };
    for (int i = 0; i < n; ++i) {
        int l = i ? path[i - 1].right : path.front().left;
        int r = i + 1 < n ? path[i].left : path.back().right;
        auto &a = b.phones[l], &c = b.phones[r];
        auto [x, y] = couple(bank, a, c);
        int left = seq[i].frames / 2, right = seq[i].frames - left;
        // Keep the full CV onset and VC offset transitions at natural speech speed so consonants stay crisp,
        // and sustain monotonically across the cleanest 1-2 steady voiced frames at the vowel nucleus (zero stutter).
        auto sustain = [&](const Source &v, double cut, int length, bool first) {
            int center = std::clamp(int(cut), v.start, v.end - 1);
            int best = center;
            for (int t = v.start; t < v.end; ++t)
                if (bank.f0[t] > 0 && (!bank.f0[best] || std::abs(t - center) < std::abs(best - center))) best = t;
            int lo = best, hi = best;
            if (lo > v.start + 1 && bank.f0[lo - 1] > 0) --lo;
            if (hi + 1 < v.end - 1 && bank.f0[hi + 1] > 0) ++hi;
            int nat_edge = first ? std::max(4, lo - v.start) : std::max(4, v.end - hi);
            int edge = std::min(nat_edge, std::max(4, length / 2));
            int body = length - edge;
            if (first) {
                piece(v.start, lo, edge);
                piece(lo, best, body);
            } else {
                piece(best, hi, body);
                piece(hi, v.end, edge);
            }
        };
        bool hold = singing && nucleus(seq[i].sym) && left >= 14;
        if (hold)
            sustain(a, x, left, true);
        else
            piece(a.start, x, left);
        if (l != r) plan.joins.push_back(int(plan.pieces.size() / 3));
        if (hold)
            sustain(c, y, right, false);
        else
            piece(y, c.end, right);
    }
    return plan;
}

vector<double> perform(const tt_bank &bank, const SpokenPlan &p, int sr) {
    double *data = nullptr;
    int32_t n = 0;
    int rc = tt_render_spoken(&bank, p.pieces.data(), int(p.pieces.size() / 3), p.joins.data(), int(p.joins.size()),
                              p.f0.data(), int(p.f0.size()), p.warp, p.breath, p.tilt, p.rough, p.sub, 1, p.seed, sr,
                              &data, &n);
    std::unique_ptr<double, decltype(&tt_free)> owner(data, tt_free);
    if (rc == 2) throw std::bad_alloc();
    require(!rc && n > 0, "spoken synthesis failed");
    vector<double> out(data, data + n);
    // Warm 7.2 kHz one-pole smoothing tames metallic minimum-phase vocoder fizz while keeping consonants clear.
    const double alpha = 1.0 - std::exp(-6.283185307179586 * 7200.0 / double(sr));
    double lp = 0.0;
    for (double &v : out) {
        lp += alpha * (v - lp);
        v = lp;
    }
    return out;
}

namespace {
double duration(const PlanIndex &b, const vector<Target> &seq, int i, bool last) {
    auto &p = seq[i];
    bool v = vowel(p.sym), f = p.flags & 2;
    if (b.durations.empty()) return v ? (p.stress ? .135 : .09) : .065;
    string ph = "ph=" + p.sym;
    double logd = predict(b.durations, {{ph, 1},
                                        {"prev=" + klass(seq[i - 1].sym), 1},
                                        {"next=" + klass(seq[i + 1].sym), 1},
                                        {"stress", double(p.stress)},
                                        {"initial", double(p.flags & 1)},
                                        {"final", double(f)},
                                        {"last_word", double(last)},
                                        {"stress*last", double(p.stress && last)},
                                        {"vowel*last", double(v && last)},
                                        {"vowel*final", double(v && f)},
                                        {"pause_next", double(seq[i + 1].sym == "_")},
                                        {ph + "*stress", double(p.stress)}});
    return std::clamp(std::exp(logd), .01, .8);
}

struct Tune {
    double start, end, post_start, post_end, terminal, stretch;
};
const map<string, Tune> tunes = {{"?", {-1.5, 8, 6, 2, 7, 1.1}},
                                 {"?wh", {0, 5, 3, 0, 4, 1.05}},
                                 {"!", {5, 3, 1, -6, -4, 1.05}},
                                 {"?!", {0, 11, 8, 1, 10.5, 1.3}},
                                 {"…", {-.5, -1, -1, -1.5, -1, 1.45}}};

using Pitch = std::array<double, 2>;
void intonation(const PlanIndex &b, const vector<Target> &seq, const Phrase &ph, const vector<int> &idx,
                bool first_phrase, bool last_phrase, double final, vector<Pitch> &targets) {
    int n = int(idx.size());
    if (!n) return;
    int first = -1, nuclear = n - 1;
    for (int k = 0; k < n; ++k)
        if (seq[idx[k]].stress) {
            if (first < 0) first = k;
            nuclear = k;
        }
    string kind = ph.kind;
    if (b.real && (!b.kinds.count(kind) || b.kinds.at(kind) < 200))
        kind = kind == "?!" ? "?" : kind == "…" ? "," : kind;
    if (kind == "?" && ph.wh) kind = "?wh";
    double mean = 0;
    for (int k = 0; k < n; ++k) {
        auto &p = seq[idx[k]];
        int tail = n - 1 - k;
        string place = k == nuclear ? "nuc" : k > nuclear ? "post" : p.stress ? "pre_acc" : "pre";
        double rel = double(k) / std::max(1, n - 1);
        Features row = {{"end=" + std::to_string(std::min(tail, 4)), 1},
                        {"start=" + std::to_string(std::min(k, 2)), 1},
                        {"stress", double(p.stress)},
                        {"place=" + place, 1},
                        {kind + ":" + place, 1},
                        {kind + ":end=" + std::to_string(std::min(tail, 2)), 1},
                        {"first_accent", double(k == first)},
                        {"rel", rel},
                        {"first_phrase", double(first_phrase)},
                        {"last_phrase", double(last_phrase)},
                        {"word_final", double(bool(p.flags & 2))},
                        {"kind=" + kind, 1}};
        double base = .09 - .22 * rel;
        auto &t = targets[idx[k]];
        t = b.start.empty() ? Pitch{base, base + (p.stress ? .14 : -.05)}
                            : Pitch{predict(b.start, row), predict(b.end, row)};
        mean += (t[0] + t[1]) / (2 * n);
    }
    double widen = b.real ? (ph.kind == "?!" ? 1.6 : 1.) : (ph.kind == "!" ? 1.25 : 1.);
    for (int i : idx)
        for (double &x : targets[i]) x = mean + widen * (x - mean);
    if (!b.real && tunes.count(kind)) {
        if (kind == "?wh")
            for (double &x : targets[idx[0]]) x += 1.5 / 12;
        auto &t = tunes.at(kind);
        int post = n - 1 - nuclear;
        targets[idx[nuclear]] = {t.start / 12, (post ? t.end : t.terminal) / 12};
        for (int j = 0; j < post * 2; ++j)
            targets[idx[nuclear + 1 + j / 2]][j % 2] =
                (t.post_start + (t.post_end - t.post_start) * j / (2 * post - 1)) / 12;
    }
    if (one(ph.kind, {".", "!", ","}))
        for (int k = nuclear; k < n; ++k) {
            double amount = final * (k - nuclear + 1) / (n - nuclear) / 12;
            targets[idx[k]][0] += .5 * amount;
            targets[idx[k]][1] += amount;
        }
}

Track speech_track(const PlanIndex &b, const vector<Phrase> &phrases, const Speaker &s, double final, double pause) {
    Track t;
    auto &seq = t.phones;
    seq.push_back({"_", false, 0, -1, 6, .03});
    vector<Pitch> targets;
    for (auto &ph : phrases) {
        int begin = int(seq.size());
        seq.insert(seq.end(), ph.phones.begin(), ph.phones.end());
        bool last = &ph == &phrases.back();
        double gap = ph.kind == "," ? .08 : ph.kind == "…" ? .6 : ph.kind == "?!" ? .42 : .38;
        seq.push_back({"_", false, 0, -1, 0, last ? .08 : gap * pause / s.rate});
        targets.resize(seq.size());
        int end = int(seq.size()) - 1, nuclear = -1;
        vector<int> idx;
        bool last_word = true;
        for (int i = end - 1; i >= begin; --i) {
            auto &p = seq[i];
            p.seconds = duration(b, seq, i, last_word) / s.rate;
            if (p.flags & 1) last_word = false;
        }
        for (int i = begin; i < end; ++i)
            if (nucleus(seq[i].sym)) {
                idx.push_back(i);
                if (seq[i].stress) nuclear = i;
            }
        if (nuclear < 0 && !idx.empty()) nuclear = idx.back();
        if (nuclear >= 0 && tunes.count(ph.kind))
            for (int i = nuclear; i < end; ++i) seq[i].seconds *= tunes.at(ph.kind).stretch;
        intonation(b, seq, ph, idx, &ph == &phrases.front(), last, final, targets);
    }
    vector<double> times, values;
    int frames = 0;
    for (size_t i = 0; i < seq.size(); ++i) {
        auto &p = seq[i];
        p.frames = 2 * std::max(1, int(std::nearbyint(p.seconds * 100)));
        if (nucleus(p.sym))
            for (int j = 0; j < 2; ++j) {
                times.push_back(frames + (.25 + .5 * j) * p.frames);
                values.push_back(targets[i][j] * s.range);
            }
        frames += p.frames;
        require(frames <= 24000, "speech exceeds 120 seconds");
    }
    vector<double> raw(frames);
    if (!times.empty())
        for (int i = 0; i < frames; ++i) raw[i] = interp(i, times.data(), values.data(), times.size());
    for (int i = 0; i < frames; ++i) {
        double y = 0;
        for (int j = 1; j <= 10; ++j)
            y += raw[std::clamp(i + j - 6, 0, frames - 1)] * (1 - std::cos(6.283185307179586 * j / 11)) / 11;
        t.f0.push_back(std::clamp(s.pitch * std::exp2(y), 35., 2000.));
    }
    return t;
}

string trim(const string &s) {
    auto a = s.find_first_not_of(" \t\n\r");
    return a == string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\n\r") - a + 1);
}
} // namespace

double bank_natural_pitch(const tt_bank *bank) {
    return (bank && bank->plan) ? bank->plan->pitch : 0.0;
}

void pitch_wander(vector<double> &f0, double semitones, uint64_t seed) {
    if (!semitones) return;
    auto wander = noise(key(seed, "jitter"), f0.size() / 33 + 2);
    for (size_t i = 0; i < f0.size(); ++i) {
        double w = .5 - .5 * std::cos(3.141592653589793 * (i % 33) / 33);
        double delta = (1 - w) * wander[i / 33] + w * wander[i / 33 + 1];
        f0[i] *= std::exp2(semitones * delta / 12);
    }
}

vector<SpokenPlan> plan_natural(const tt_bank &bank, const Json &params, Speaker base, uint64_t seed) {
    require(bool(bank.plan), "natural speech requires a TVB2 plan");
    auto &b = *bank.plan;
    auto text = label(params, "text"), lang = label(params, "lang", b.lang.c_str());
    require(text.size() <= 4096, "text too long");
    auto speaker = params.get("speaker");
    if (!speaker || !speaker->get("pitch")) base.pitch = b.pitch;
    if (!speaker || !speaker->get("tract")) base.tract = b.tract;
    auto e = emotion(label(params, "emotion", "neutro"));
    double k = number(params, "intensity", .8, 0, 1), total = 0;
    vector<SpokenPlan> plans;
    size_t pos = 0;
    for (;;) {
        auto open = text.find('[', pos);
        string part = trim(text.substr(pos, open - pos));
        if (!part.empty()) {
            Speaker s = base;
            // Keep natural bank voices inside a realistic human pitch and brightness envelope
            // so excited emotions sound bright and expressive rather than buzzy or strained.
            double pitch_st = std::clamp(e.pitch * k, -3.5, 2.8);
            double tilt_db = std::clamp(e.tilt * k, -1.0, 0.4);
            s.pitch = std::clamp(s.pitch * std::exp2(pitch_st / 12), b.pitch * .72, b.pitch * 1.38);
            s.range *= 1 + (e.range - 1) * k;
            s.rate *= 1 + (e.rate - 1) * k;
            s.tilt *= std::exp2(tilt_db / 3);
            s.breath += std::max(0.0, e.breath) * k / 1.5;
            if (e.breath * k >= 1) s.whisper = 1;
            s.jitter += e.jitter * k;
            double pause = 1 + (e.pause - 1) * k;
            auto phrases = transcribe(part, lang, b.accent == "pt");
            auto track = speech_track(b, phrases, s, e.final * k, pause);
            bool terminal = std::string_view(".!?").find(part.back()) != string::npos ||
                            (part.size() >= 3 && part.substr(part.size() - 3) == "…");
            double gap = terminal ? .3 * pause : .05;
            total += track.f0.size() * .005 + (open == string::npos ? 0 : gap);
            require(total <= 120, "speech exceeds 120 seconds");
            auto voice_seed = key(seed, "spoken", int(plans.size()));
            auto plan = select_units(bank, std::move(track), s, voice_seed, false);
            pitch_wander(plan.f0, s.jitter, voice_seed);
            for (auto &f : plan.f0) f = std::round(f * 10) / 10;
            plan.gap = gap;
            plans.push_back(std::move(plan));
        }
        if (open == string::npos) break;
        auto close = text.find(']', open);
        require(close != string::npos, "unclosed emotion tag");
        auto tag = text.substr(open + 1, close - open - 1);
        auto colon = tag.find(':');
        e = emotion(trim(tag.substr(0, colon)));
        k = .8;
        if (colon != string::npos) {
            auto value = trim(tag.substr(colon + 1));
            auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, k);
            require(parsed.ec == std::errc() && parsed.ptr == end && k >= 0 && k <= 1, "invalid tag intensity");
        }
        pos = close + 1;
    }
    require(!plans.empty(), "nothing to say");
    return plans;
}
} // namespace tune

extern "C" int32_t tt_bank_set_plan(tt_bank *bank, const char *json) {
    using namespace tune;
    last_error.clear();
    try {
        require(bank && json, "missing bank or plan");
        bank->plan = std::make_shared<PlanIndex>(*bank, Json::parse(json));
        return 0;
    } catch (const std::bad_alloc &) {
        last_error = "out of memory";
        return 2;
    } catch (const std::exception &e) {
        last_error = e.what();
        return 1;
    }
}

extern "C" int32_t tt_bank_has_plan(const tt_bank *bank) { return bank && bank->plan; }

extern "C" int32_t tt_render_speech_natural(const tt_bank *bank, const char *json, int32_t sr, float **out,
                                            int32_t *n) {
    using namespace tune;
    return render_compact(
        json, sr, out, n,
        [&](const Json &j, Speaker s, uint64_t seed) {
            require(bank, "missing bank");
            auto plans = plan_natural(*bank, j, s, seed);
            vector<double> audio;
            for (auto &p : plans) {
                auto samples = perform(*bank, p, sr);
                audio.insert(audio.end(), samples.begin(), samples.end());
                if (&p != &plans.back()) audio.insert(audio.end(), size_t(p.gap * sr), 0.);
            }
            voice_highpass(audio, sr);
            return audio;
        },
        VOICE_PEAK);
}

extern "C" int32_t tt_render_babble_natural(const tt_bank *bank, const char *json, int32_t sr, float **out,
                                            int32_t *n) {
    using namespace tune;
    return render_compact(
        json, sr, out, n,
        [&](const Json &j, Speaker s, uint64_t seed) {
            require(bank && bank->plan, "natural babble requires a TVB2 plan");
            const auto &b = *bank->plan;
            auto text = label(j, "text");
            require(text.size() <= 4096, "text too long");
            // Build a short, warm, human-sounding gibberish phrase (2..6 syllables) matching
            // the punctuation and cadence of `text`, rendered through the real human voice bank.
            static constexpr const char *ONSETS[] = {"m", "n", "l", "r", "v", "d", "b", "t", "p", "k", "s", "f", ""};
            static constexpr const char *VOWELS[] = {"a", "e", "o", "i", "u", "a", "o", "e"};
            static constexpr const char *CODAS[] = {"", "", "", "m", "n", "l", "s", "r"};
            char mark = '.';
            for (auto it = text.rbegin(); it != text.rend(); ++it) {
                if (*it == '?' || *it == '!' || *it == '.') {
                    mark = *it;
                    break;
                }
            }
            int words_in = 1;
            for (char c : text)
                if (c == ' ') ++words_in;
            int n_words = std::clamp(words_in / 2 + 1, 2, 3);
            std::string gib;
            for (int w = 0; w < n_words; ++w) {
                if (w) gib += ' ';
                int syls = 1 + int(uniform(key(seed, "bn_len", uint64_t(w))) * 2);
                for (int q = 0; q < syls; ++q) {
                    uint64_t k0 = key(seed, "bn_syl", uint64_t(w * 8 + q));
                    gib += ONSETS[int(uniform(key(k0, "c")) * 13) % 13];
                    gib += VOWELS[int(uniform(key(k0, "v")) * 8) % 8];
                    if (q + 1 == syls) gib += CODAS[int(uniform(key(k0, "k")) * 8) % 8];
                }
            }
            gib += mark;
            // Clamp speaker pitch comfortably around the bank's own voice so chatter stays warm & natural.
            auto spk = j.get("speaker");
            if (!spk || !spk->get("pitch")) s.pitch = b.pitch;
            else s.pitch = std::clamp(s.pitch, b.pitch * .78, b.pitch * 1.28);
            if (!spk || !spk->get("tract")) s.tract = b.tract;
            else s.tract = std::clamp(s.tract, b.tract * .88, b.tract * 1.14);
            s.breath = std::max(s.breath, 0.09);
            s.rate = std::clamp(s.rate * 1.05, 0.85, 1.25);

            auto e = emotion(label(j, "emotion", "neutro"));
            double k = number(j, "intensity", .7, 0, 1);
            double pitch_st = std::clamp(e.pitch * k, -2.5, 2.2);
            s.pitch = std::clamp(s.pitch * std::exp2(pitch_st / 12), b.pitch * .76, b.pitch * 1.32);
            s.range *= 1 + (e.range - 1) * k * .8;
            auto phrases = transcribe(gib, "pt", true);
            auto track = speech_track(b, phrases, s, e.final * k, 1.0);
            auto voice_seed = key(seed, "babble_nat");
            auto plan = select_units(*bank, std::move(track), s, voice_seed, false);
            pitch_wander(plan.f0, std::max(s.jitter, .12), voice_seed);
            auto audio = perform(*bank, plan, sr);
            // Warm tavern-room low-pass (4.2 kHz) makes background NPC chatter cozy and non-fatiguing.
            const double alpha = 1.0 - std::exp(-6.283185307179586 * 4200.0 / double(sr));
            double lp = 0.0;
            for (double &v : audio) {
                lp += alpha * (v - lp);
                v = lp;
            }
            voice_highpass(audio, sr);
            return audio;
        },
        VOICE_PEAK);
}
