// Just enough JSON to read a voice spec (Voice.to_json()): objects, arrays, numbers, strings, true/false/null.
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace tune {

struct Json {
    enum Kind { NUL, BOOL, NUM, STR, ARR, OBJ } kind = NUL;
    double num = 0.0;
    bool integer = false;    // written without a fraction or exponent: `whole` holds it exactly (seeds are 64-bit)
    uint64_t whole = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json *get(std::string_view key) const {
        for (const auto &[k, v] : obj)
            if (k == key) return &v;
        return nullptr;
    }
    double number(std::string_view key, double fallback) const {
        const Json *v = get(key);
        return v && v->kind == NUM ? v->num : fallback;
    }
    std::string text(std::string_view key, const char *fallback) const {
        const Json *v = get(key);
        return v && v->kind == STR ? v->str : fallback;
    }
    const std::vector<Json> &list(std::string_view key) const {
        static const std::vector<Json> none;
        const Json *v = get(key);
        return v && v->kind == ARR ? v->arr : none;
    }

    Json *find(std::string_view key) {
        for (auto &[k, v] : obj)
            if (k == key) return &v;
        return nullptr;
    }
    void put(std::string_view key, Json value) {   // add or replace a field of an object
        if (Json *v = find(key))
            *v = std::move(value);
        else
            obj.emplace_back(std::string(key), std::move(value));
    }
    static Json of(double v) {
        Json j;
        j.kind = NUM;
        j.num = v;
        return j;
    }
    static Json of(const std::vector<double> &values) {
        Json j;
        j.kind = ARR;
        for (double v : values) j.arr.push_back(of(v));
        return j;
    }
    static Json of(const std::vector<std::vector<double>> &rows) {
        Json j;
        j.kind = ARR;
        for (const auto &r : rows) j.arr.push_back(of(r));
        return j;
    }

    static Json parse(std::string_view text) {
        std::size_t i = 0;
        Json out = value(text, i);
        skip(text, i);
        if (i != text.size()) throw std::runtime_error("trailing characters after the JSON value");
        return out;
    }

private:
    static void skip(std::string_view s, std::size_t &i) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    }
    static void expect(std::string_view s, std::size_t &i, char c) {
        skip(s, i);
        if (i >= s.size() || s[i] != c) throw std::runtime_error(std::string("expected '") + c + "' in the JSON");
        ++i;
    }
    static void utf8(std::string &out, uint32_t c) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 63));
            out += static_cast<char>(0x80 | ((c >> 6) & 63));
            out += static_cast<char>(0x80 | (c & 63));
        }
    }
    static uint32_t hex4(std::string_view s, std::size_t &i) {
        uint32_t c = 0;
        if (i + 4 > s.size()) throw std::runtime_error("short unicode escape");
        const char *p = s.data() + i;
        if (std::from_chars(p, p + 4, c, 16).ptr != p + 4) throw std::runtime_error("bad unicode escape");
        i += 4;
        return c;
    }
    static std::string string(std::string_view s, std::size_t &i) {
        expect(s, i, '"');
        std::string out;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (static_cast<unsigned char>(c) < 32) throw std::runtime_error("control character in JSON");
            const auto lead = static_cast<unsigned char>(c);
            if (lead >= 128) {
                int n = lead < 224 ? 1 : lead < 240 ? 2 : 3;
                if (lead < 194 || lead > 244 || s.size()-i < size_t(n))
                    throw std::runtime_error("invalid UTF-8");
                uint32_t cp = lead & (63 >> n);
                for (int j=0; j<n; ++j) {
                    auto part = static_cast<unsigned char>(s[i++]);
                    if ((part & 192) != 128) throw std::runtime_error("invalid UTF-8");
                    cp = (cp << 6) | (part & 63);
                }
                if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
                    (cp >= 0xd800 && cp <= 0xdfff)) throw std::runtime_error("invalid UTF-8");
                utf8(out, cp);
                continue;
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) break;
            switch (c = s[i++]) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    uint32_t u = hex4(s, i);
                    if (u >= 0xd800 && u < 0xdc00 && s.substr(i, 2) == "\\u") {
                        i += 2;
                        uint32_t low = hex4(s, i);
                        if (low < 0xdc00 || low > 0xdfff) throw std::runtime_error("bad surrogate pair");
                        u = 0x10000 + (u - 0xd800) * 1024 + low - 0xdc00;
                    }
                    if (u >= 0xd800 && u <= 0xdfff) throw std::runtime_error("bad surrogate");
                    utf8(out, u);
                    break;
                }
                case '"': case '\\': case '/': out += c; break;
                default: throw std::runtime_error("bad JSON escape");
            }
        }
        if (i >= s.size()) throw std::runtime_error("unterminated string in the JSON");
        ++i;
        return out;
    }
    static Json value(std::string_view s, std::size_t &i, int depth = 0) {
        if (depth > 64) throw std::runtime_error("JSON nested too deeply");
        skip(s, i);
        if (i >= s.size()) throw std::runtime_error("unexpected end of the JSON");
        Json v;
        const char c = s[i];
        if (c == '{') {
            v.kind = OBJ;
            ++i;
            skip(s, i);
            if (i < s.size() && s[i] == '}') return ++i, v;
            for (;;) {
                std::string k = string(s, i);
                expect(s, i, ':');
                v.obj.emplace_back(std::move(k), value(s, i, depth + 1));
                skip(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                expect(s, i, '}');
                return v;
            }
        }
        if (c == '[') {
            v.kind = ARR;
            ++i;
            skip(s, i);
            if (i < s.size() && s[i] == ']') return ++i, v;
            for (;;) {
                v.arr.push_back(value(s, i, depth + 1));
                skip(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                expect(s, i, ']');
                return v;
            }
        }
        if (c == '"') {
            v.kind = STR;
            v.str = string(s, i);
            return v;
        }
        static const std::tuple<const char *, Kind, bool> words[] = {{"true", BOOL, true}, {"false", BOOL, false},
                                                                     {"null", NUL, false}};
        for (const auto &[word, kind, flag] : words)
            if (s.substr(i, std::char_traits<char>::length(word)) == word) {
                i += std::char_traits<char>::length(word);
                v.kind = kind;
                v.num = flag;
                return v;
            }
        std::size_t end = i;
        while (end < s.size() && std::string_view("+-0123456789.eE").find(s[end]) != std::string_view::npos) ++end;
        if (end == i) throw std::runtime_error("unexpected character in the JSON");
        const char *first = s.data() + i, *last = s.data() + end;
        i = end;
        v.kind = NUM;
        // from_chars: correctly rounded (Python's repr floats come back exactly) and blind to the host's locale
        const char *digits = first + (*first == '-');
        const auto parsed = std::from_chars(first, last, v.num);
        if (parsed.ec != std::errc() || parsed.ptr != last || digits == last || *digits < '0' || *digits > '9' ||
            (*digits == '0' && digits + 1 < last && digits[1] >= '0' && digits[1] <= '9') ||
            last[-1] == '.' || std::string_view(first, last - first).find(".e") != std::string_view::npos ||
            std::string_view(first, last - first).find(".E") != std::string_view::npos)
            throw std::runtime_error("bad number in the JSON");
        v.integer = std::string_view(first, last - first).find_first_of(".eE") == std::string_view::npos;
        if (v.integer && *first != '-' && std::from_chars(first, last, v.whole).ec != std::errc())
            throw std::runtime_error("integer overflow");
        if (v.integer && *first == '-') {
            int64_t w = 0;
            if (std::from_chars(first, last, w).ec != std::errc()) throw std::runtime_error("integer overflow");
            v.whole = static_cast<uint64_t>(w);
        }
        return v;
    }
};

}  // namespace tune
