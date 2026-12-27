// Rule front end, using the same ASCII phone alphabet for both engines.
#pragma once
#include "planner.hpp"
#include <map>
#include <set>

namespace tune::g2p {
using Word = std::u32string;
using std::string;
using std::string_view;
using std::u32string_view;
using std::vector;

inline bool in(char32_t c, u32string_view letters) { return letters.find(c) != letters.npos; }
inline bool one(string_view s, std::initializer_list<string_view> choices) {
    return std::find(choices.begin(), choices.end(), s) != choices.end();
}
inline bool ends(u32string_view w, std::initializer_list<u32string_view> endings) {
    for (auto e : endings)
        if (w.size() >= e.size() && w.substr(w.size() - e.size()) == e) return true;
    return false;
}

// g2p_pt.py spelling exceptions and function words.
inline const std::set<Word> CLITICS = {
    U"a",    U"ao",  U"aos", U"as", U"com", U"da",  U"das", U"de",  U"do",  U"dos",  U"e",  U"em", U"lhe",
    U"lhes", U"mas", U"me",  U"na", U"nas", U"nem", U"no",  U"nos", U"num", U"numa", U"o",  U"os", U"por",
    U"pra",  U"pro", U"que", U"se", U"sem", U"te",  U"um",  U"uns", U"vos", U"à",    U"às",
};
inline const std::set<Word> CLOSED_MID = {
    U"boca", U"cedo",  U"cerca", U"cercas", U"esposa", U"esposas", U"força", U"forças", U"medo",  U"mesa",  U"moça",
    U"pela", U"pelas", U"pelo",  U"perda",  U"pessoa", U"pessoas", U"seda",  U"toda",   U"todas", U"verde", U"verdes",
};
inline const std::set<Word> KW_WORDS = {
    U"aguenta",    U"aguentar",  U"arguir", U"bilíngue",  U"cinquenta",  U"consequência", U"delinquente",
    U"eloquente",  U"equestre",  U"equino", U"frequente", U"frequência", U"linguiça",     U"pinguim",
    U"quinquênio", U"quiproquó", U"sagui",  U"sequência", U"tranquila",  U"tranquilo",    U"unguento",
};
inline const std::set<Word> X_AS_S = {
    U"aproxim", U"auxili", U"maxim", U"proxim", U"sintax", U"trouxe", U"trouxer",
};
inline const std::set<Word> X_AS_KS = {
    U"afix",   U"anex",   U"axil",  U"axiom", U"boxe",    U"complex", U"conex", U"convex",  U"crucifix",
    U"fenix",  U"fixa",   U"fixar", U"fixo",  U"flexa",   U"flexi",   U"fluxo", U"influx",  U"intoxic",
    U"lexic",  U"maxila", U"nexo",  U"onix",  U"ortodox", U"oxid",    U"oxig",  U"paradox", U"prefix",
    U"reflex", U"saxof",  U"sexo",  U"sexu",  U"sufix",   U"taxi",    U"toxic", U"xerox",
};
inline const std::set<Word> WH_WORDS = {
    U"aonde",  U"cadê",   U"como",    U"onde",   U"porque",  U"quais", U"qual",
    U"quando", U"quanta", U"quantas", U"quanto", U"quantos", U"que",   U"quem",
};
inline const std::set<Word> WH_PAIRS = {
    U"até quando", U"com quem",  U"de onde",  U"de que",   U"de quem", U"desde quando", U"em que",   U"o que",
    U"o quê",      U"para onde", U"para que", U"por onde", U"por que", U"por quê",      U"pra onde", U"pra que",
};
inline const Word UNITS[] = {
    U"zero", U"um",   U"dois", U"três",  U"quatro",  U"cinco",  U"seis",      U"sete",      U"oito",    U"nove",
    U"dez",  U"onze", U"doze", U"treze", U"catorze", U"quinze", U"dezesseis", U"dezessete", U"dezoito", U"dezenove",
};
inline const Word TENS[] = {
    U"_", U"_", U"vinte", U"trinta", U"quarenta", U"cinquenta", U"sessenta", U"setenta", U"oitenta", U"noventa",
};
inline const Word HUNDREDS[] = {
    U"_",          U"cento",      U"duzentos",   U"trezentos",  U"quatrocentos",
    U"quinhentos", U"seiscentos", U"setecentos", U"oitocentos", U"novecentos",
};

inline Word cardinal(int n) {
    if (n < 20) return UNITS[n];
    if (n == 100) return U"cem";
    int d = n < 100 ? 10 : n < 1000 ? 100 : 1000;
    int r = n % d;
    Word head = d == 10 ? TENS[n / d] : d == 100 ? HUNDREDS[n / d] : n < 2000 ? U"mil" : cardinal(n / d) + U" mil";
    return r ? head + (r < 100 || r % 100 == 0 ? U" e " : U" ") + cardinal(r) : head;
}

inline string x_sound(Word w, int i, char32_t prev, bool after_v, bool last) {
    if (!i) return "S";
    for (auto &c : w) {
        auto pos = u32string_view(U"áàâãéêíóôõúüç").find(c);
        if (pos != Word::npos) c = U"aaaaeeiooouuc"[pos];
    }
    for (auto &stem : X_AS_S)
        if (w.find(stem) != Word::npos) return "s";
    for (auto &stem : X_AS_KS)
        if (w.find(stem) != Word::npos) return "ks";
    if (i == 1 && prev == 'e') return after_v ? "z" : "s";
    return last ? "ks" : after_v ? "S" : "s";
}

struct Unit {
    char32_t g;
    char type;
    string ph{};
    int syl = 0;
};

inline vector<Target> portuguese(const Word &word, bool clitic) {
    constexpr auto vowels = U"aeiouáéíóúâêôãõàü";
    constexpr auto front = U"eéêiíy";
    constexpr auto obstruents = U"pbtdcgfvkG";
    static const std::map<Word, char32_t> digraph = {
        {U"ch", 'S'}, {U"lh", 'L'}, {U"nh", 'J'}, {U"rr", 'R'}, {U"ss", '$'}};
    vector<Unit> u;
    for (size_t i = 0; i < word.size(); ++i) {
        auto two = word.substr(i, 2);
        char32_t c = word[i], next = i + 2 < word.size() ? word[i + 2] : 0;
        if (auto it = digraph.find(two); it != digraph.end()) {
            u.push_back({it->second, 'C'});
            ++i;
        } else if (in(c, U"qg") && in(word[i + 1], U"uü") && in(next, vowels)) {
            u.push_back({c == 'q' ? U'k' : U'G', 'C'});
            if (word[++i] == U'ü' || KW_WORDS.count(word) || !in(next, front)) u.push_back({'u', 'G'});
        } else if (next && (two == U"sç" || ((two == U"sc" || two == U"xc") && in(next, front)))) {
            u.push_back({'$', 'C'});
            ++i;
        } else if (c != 'h')
            u.push_back({c, in(c, vowels) ? 'V' : 'C'});
    }
    int n = int(u.size());
    u.resize(n + 3); // lookahead sentinels
    for (int i = 1; i < n; ++i) {
        auto &x = u[i];
        auto &p = u[i - 1];
        if (x.type != 'V' || p.type != 'V') continue;
        if (in(x.g, U"iu") && p.g != x.g && u[i + 1].g != 'J' &&
            !(in(u[i + 1].g, U"rlzmn") && (i + 2 == n || u[i + 2].type == 'C')))
            x.type = 'G';
        if (in(p.g, U"ãõ") && in(x.g, U"oe")) {
            x.type = 'G';
            x.g = x.g == 'o' ? 'u' : 'i';
        }
    }

    // Keep falling glides with the nucleus and stop + liquid clusters in the next onset.
    int last = -1, syll = 0, explicit_stress = -1, nasal_stress = -1;
    for (int i = 0; i < n; ++i) {
        u[i].syl = syll;
        if (u[i].type != 'V') continue;
        if (last >= 0) {
            int start = last + 1 + (u[last + 1].type == 'G');
            int k = i;
            if (k > start && u[k - 1].type == 'G') --k;
            if (k > start) --k;
            if (k > start && in(u[k].g, U"rl") && in(u[k - 1].g, obstruents)) --k;
            if (k > start && u[k - 1].type == 'G') --k;
            ++syll;
            for (; k <= i; ++k) u[k].syl = syll;
        }
        last = i;
        if (explicit_stress < 0 && in(u[i].g, U"áéíóúâêô")) explicit_stress = syll;
        if (nasal_stress < 0 && in(u[i].g, U"ãõ")) nasal_stress = syll;
    }
    bool penult = ends(word, {U"a", U"e", U"o", U"as", U"es", U"os", U"am", U"em", U"ens"});
    int stress = clitic                 ? -1
                 : explicit_stress >= 0 ? explicit_stress
                 : nasal_stress >= 0    ? nasal_stress
                                        : std::max(0, syll - int(penult));
    for (int i = 0; i < n; ++i) {
        auto &x = u[i], &next = u[i + 1];
        char32_t c = x.g;
        if (x.type == 'G') {
            x.ph = c == 'i' ? "j" : "w";
            if (i && in(u[i - 1].g, U"ãõ")) x.ph += "~";
        }
        if (x.type != 'V') continue;
        static const string base[] = {"a", "e", "i", "o", "u",  "a",  "E", "i", "O",
                                      "u", "6", "e", "o", "6~", "o~", "a", "u"};
        x.ph = base[u32string_view(vowels).find(c)];
        if (x.syl > stress && in(c, U"aeo")) {
            if (c == 'a' && x.syl == syll) x.ph = "6";
            if (c == 'e') x.ph = "I";
            if (c == 'o') x.ph = "U";
        }
        if (x.syl == stress && in(c, U"eo") && !CLOSED_MID.count(word) &&
            !ends(word, {U"esa", U"eza", U"oa", U"esas", U"ezas", U"oas"}) &&
            ((in(next.g, U"rl") && u[i + 2].type == 'C') || (next.g == 'l' && i + 2 == n) ||
             (x.syl == syll - 1 && ends(word, {U"a", U"as"}))))
            x.ph = c == 'e' ? "E" : "O";
        if (in(next.g, U"mn") && (i + 2 == n || u[i + 2].type == 'C')) {
            x.ph = one(x.ph, {"a", "6"})   ? "6~"
                   : one(x.ph, {"e", "E"}) ? "e~"
                   : one(x.ph, {"i", "I"}) ? "i~"
                   : one(x.ph, {"o", "O"}) ? "o~"
                   : one(x.ph, {"u", "U"}) ? "u~"
                                           : x.ph;
            next.ph = "-";
            if (i + 2 == n || (i + 3 == n && u[i + 2].g == 's')) {
                if ((in(c, U"eéê") && next.g == 'm') || (next.g == 'n' && i + 2 < n)) x.ph = "e~";
                if (x.ph == "e~") next.ph = "j~";
                if (x.ph == "6~" && c == 'a') next.ph = "w~";
            }
        }
    }
    vector<Target> out;
    for (int i = 0; i < n; ++i) {
        auto &x = u[i], &next = u[i + 1];
        auto &prev = u[i ? i - 1 : n];
        bool pv = i && prev.type != 'C', nv = i + 1 < n && next.type != 'C';
        string ph = x.ph;
        if (ph == "-") continue;
        if (ph.empty()) switch (x.g) {
            case 'G':
                ph = "g";
                break;
            case 't':
            case 'd':
                ph = one(next.ph, {"i", "I", "i~"}) ? (x.g == 't' ? "tS" : "dZ") : (x.g == 't' ? "t" : "d");
                break;
            case 'c':
                ph = in(next.g, front) ? "s" : "k";
                break;
            case 'q':
                ph = "k";
                break;
            case U'ç':
            case '$':
                ph = "s";
                break;
            case 'g':
                ph = in(next.g, front) && next.type == 'V' ? "Z" : "g";
                break;
            case 'j':
                ph = "Z";
                break;
            case 'r':
                ph = !i || in(prev.g, U"nls") || (!nv && pv) ? "R" : "r";
                break;
            case 'l':
                ph = nv ? "l" : "w";
                break;
            case 's':
                ph = i && ((pv && nv) || in(next.g, U"bdgvzjmnlrLJZ")) ? "z" : "s";
                break;
            case 'z':
                ph = i + 1 == n ? "s" : "z";
                break;
            case 'x':
                ph = i && prev.type == 'G' ? "S" : x_sound(word, i, prev.g, nv, i + 1 == n);
                break;
            case 'y':
                ph = "j";
                break;
            default:
                ph = char(x.g);
            }
        if (ph == "ks") {
            out.push_back({"k", false, 0, x.syl});
            ph = "s";
        }
        out.push_back({ph, x.type == 'V' && x.syl == stress, 0, x.syl});
    }
    return out;
}

// Approximate English with the bank inventory. Diphthongs have one nucleus.
inline vector<Target> english(const Word &w) {
    static const std::map<Word, string> common = {
        {U"the", "d 6"},    {U"of", "6 v"},     {U"to", "t u"},          {U"you", "j u"},   {U"one", "w 6 n"},
        {U"are", "a r"},    {U"i", "a j"},      {U"my", "m a j"},        {U"our", "a w r"}, {U"your", "j o r"},
        {U"who", "R u"},    {U"what", "w 6 t"}, {U"where", "w E r"},     {U"we", "w i"},    {U"he", "R i"},
        {U"be", "b i"},     {U"me", "m i"},     {U"do", "d u"},          {U"is", "I z"},    {U"was", "w 6 z"},
        {U"love", "l 6 v"}, {U"come", "k 6 m"}, {U"world", "w 6 r l d"}, {U"have", "h a v"}};
    static const std::pair<Word, string> rules[] = {
        {U"tion", "S 6 n"}, {U"sion", "Z 6 n"}, {U"igh", "a j"}, {U"tch", "tS"}, {U"dge", "dZ"}, {U"ear", "i r"},
        {U"air", "E r"},    {U"all", "O l"},    {U"ch", "tS"},   {U"sh", "S"},   {U"ph", "f"},   {U"th", "t"},
        {U"ng", "N"},       {U"ck", "k"},       {U"qu", "k w"},  {U"wh", "w"},   {U"wr", "r"},   {U"kn", "n"},
        {U"gh", ""},        {U"ee", "i"},       {U"ea", "i"},    {U"oo", "u"},   {U"ou", "a w"}, {U"ow", "o w"},
        {U"oa", "o w"},     {U"ai", "e j"},     {U"ay", "e j"},  {U"ey", "e j"}, {U"oy", "O j"}, {U"oi", "O j"},
        {U"au", "O"},       {U"aw", "O"},       {U"ew", "j u"},  {U"er", "6 r"}, {U"ir", "6 r"}, {U"ur", "6 r"},
        {U"or", "o r"},     {U"ar", "a r"}};
    vector<Target> out;
    auto emit = [&](string s) {
        for (size_t i = 0; i < s.size();) {
            auto j = s.find(' ', i);
            out.push_back({s.substr(i, j - i)});
            if (j == s.npos) break;
            i = j + 1;
        }
    };
    if (common.count(w))
        emit(common.at(w));
    else
        for (size_t i = 0; i < w.size();) {
            char32_t c = w[i];
            if (i && i + 1 == w.size() && c == 'e' && w.size() > 2 && w[i - 1] != 'l') break;
            bool matched = false;
            for (auto &[letters, phones] : rules)
                if (w.compare(i, letters.size(), letters) == 0) {
                    emit(phones);
                    i += letters.size();
                    matched = true;
                    break;
                }
            if (matched) continue;
            bool long_v = i + 3 == w.size() && w.back() == 'e' && !in(w[i + 1], U"aeiou");
            bool front = in(w[i + 1], U"eiy");
            switch (c) {
            case 'a':
                emit(long_v ? "e j" : "a");
                break;
            case 'e':
                emit(long_v ? "i" : "E");
                break;
            case 'i':
                emit(long_v ? "a j" : "I");
                break;
            case 'o':
                emit(long_v || i + 1 == w.size() ? "o w" : "O");
                break;
            case 'u':
                emit(long_v ? "j u" : "6");
                break;
            case 'y':
                emit(!i ? "j" : w.size() <= 3 ? "a j" : "i");
                break;
            case 'c':
                emit(front ? "s" : "k");
                break;
            case 'g':
                emit(front ? "dZ" : "g");
                break;
            case 'j':
                emit("dZ");
                break;
            case 'x':
                emit("k s");
                break;
            case 'q':
                emit("k");
                break;
            default:
                if (c < 128) emit(string(1, char(c)));
            }
            i += w[i + 1] == c ? 2 : 1;
        }
    int last = -1, syl = 0;
    for (int i = 0; i < int(out.size()); ++i) {
        out[i].syllable = syl;
        if (!nucleus(out[i].sym)) continue;
        if (last >= 0) {
            int k = i;
            if (k > last + 1 && !one(out[k - 1].sym, {"j", "w", "N"})) --k;
            if (k > last + 1 && one(out[k].sym, {"l", "r"}) &&
                one(out[k - 1].sym, {"p", "b", "k", "g", "t", "d", "f"}))
                --k;
            ++syl;
            for (; k <= i; ++k) out[k].syllable = syl;
        }
        last = i;
    }
    int stress = ends(w, {U"tion", U"sion", U"ic"})                                             ? std::max(0, syl - 1)
                 : syl && (w.substr(0, 2) == U"be" || w.substr(0, 2) == U"re" || w == U"hello") ? 1
                                                                                                : 0;
    for (auto &p : out) p.stress = p.syllable == stress && nucleus(p.sym);
    return out;
}

inline bool voiced(const string &s) {
    return one(s, {"b", "d", "g", "v", "z", "Z", "dZ", "m", "n", "J", "l", "L", "r", "R"});
}
inline bool vowel(const string &s) { return nucleus(s) || one(s, {"@", "w~", "j~"}); }

// concat.accent_pt plus phonetics.segments' short nasal before a stop.
inline vector<Target> accent_pt(const vector<Target> &src) {
    vector<Target> out;
    bool stressed = false, prior = false;
    for (size_t i = 0; i < src.size(); ++i) {
        Target p = src[i];
        if (p.flags & 1) stressed = prior = false;
        const string next = i + 1 < src.size() ? src[i + 1].sym : "_";
        bool inside = !(p.flags & 2);
        auto extra = [&](string s, int flags) { out.push_back({s, false, flags, p.syllable}); };
        string &s = p.sym;
        if (s == "R" && !vowel(next)) {
            extra("r", p.flags);
            if (inside) extra("@", 0);
        } else if (s == "e~" || s == "L") {
            out.push_back({s == "L" ? "l" : "e", p.stress, p.flags & 1, p.syllable});
            extra("j", p.flags & 2);
            if (s == "e~" && next == "j~")
                extra("N", src[++i].flags & 2);
            else if (s == "e~" && inside && one(next, {"p", "b", "t", "d", "tS", "dZ", "k", "g"}))
                extra(one(next, {"p", "b"}) ? "m" : one(next, {"k", "g"}) ? "N" : "n", 0);
        } else {
            if (s == "6") {
                if (!prior) s = "a";
                for (size_t k = i + 1; k < src.size() && !(src[k].flags & 1); ++k)
                    if (vowel(src[k].sym)) {
                        s = "a";
                        break;
                    }
            }
            if (one(s, {"a", "6"}) && inside && one(next, {"m", "n", "J"})) s = p.stress || next == "J" ? "6~" : "6";
            if (inside && vowel(next) && (s == "I" || (s == "i" && !p.stress && stressed))) s = "j";
            if (s == "s" && voiced(next)) s = "z";
            out.push_back(p);
            if (one(s, {"6~", "o~", "i~", "u~"})) {
                if (inside && one(next, {"p", "b", "t", "d", "tS", "dZ", "k", "g"}))
                    extra(one(next, {"p", "b"}) ? "m" : "N", 0);
                if ((inside && one(next, {"s", "z", "S", "Z", "f", "v"})) || (!inside && one(s, {"i~", "u~"}))) {
                    out.back().flags &= ~2;
                    extra("N", p.flags & 2);
                }
            }
        }
        prior |= vowel(src[i].sym);
        stressed |= p.stress;
    }
    return out;
}

inline Word normalize(string_view text, bool en) {
    Word result;
    for (size_t i = 0; i < text.size(); ++i) {
        char32_t c = (unsigned char)text[i];
        if (c == 0xc3 && i + 1 < text.size())
            c = 0xc0 + ((static_cast<unsigned char>(text[++i]) & 63) | 32);
        else if (text.substr(i, 3) == "…" || text.substr(i, 3) == "—") {
            c = text.substr(i, 3) == "…" ? U'…' : U',';
            i += 2;
        } else if (c >= 128)
            c = ' ';
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c >= '0' && c <= '9') {
            size_t j = i;
            while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j;
            result += ' ';
            if (!en && j - i <= 6)
                result += cardinal(std::stoi(string(text.substr(i, j - i))));
            else
                for (size_t k = i; k < j; ++k) {
                    static const Word digits[] = {U"zero", U"one", U"two",   U"three", U"four",
                                                  U"five", U"six", U"seven", U"eight", U"nine"};
                    result += (en ? digits : UNITS)[text[k] - '0'] + U" ";
                }
            i = j - 1;
            result += ' ';
        } else if (c != 39 || !en)
            result += c;
    }
    return result;
}
} // namespace tune::g2p
