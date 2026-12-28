// The little JSON winbox needs: requests between its parts and config files.
#pragma once
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Type { Null, Bool, Number, String, List, Map } type = Null;
    bool flag = false;
    double number = 0;
    std::string text;
    std::vector<Json> list;
    std::vector<std::pair<std::string, Json>> map;

    Json() {}
    Json(bool b) : type(Bool), flag(b) {}
    Json(int n) : type(Number), number(n) {}
    Json(double n) : type(Number), number(n) {}
    Json(const char *s) : type(String), text(s) {}
    Json(std::string s) : type(String), text(std::move(s)) {}
    Json(const std::vector<std::string> &l) : type(List) { for (auto &s : l) list.push_back(s); }
    Json(std::vector<std::pair<std::string, Json>> m) : type(Map), map(std::move(m)) {}

    const Json &operator[](const std::string &key) const {
        static const Json none;
        for (auto &[k, v] : map) if (k == key) return v;
        return none;
    }
    void set(const std::string &key, Json v) {
        type = Map;
        for (auto &[k, old] : map) if (k == key) { old = std::move(v); return; }
        map.emplace_back(key, std::move(v));
    }
    void drop(const std::string &key) { std::erase_if(map, [&](auto &p) { return p.first == key; }); }
    explicit operator bool() const { return type == Bool ? flag : type == Number ? number != 0 : type == String ? !text.empty() : type != Null; }

    // in: spaces to indent by, for files people read; -1 puts all on one line
    std::string dump(int in = -1) const {
        std::string out, gap = in < 0 ? "" : "\n" + std::string(in + 2, ' '), end = in < 0 || (list.empty() && map.empty()) ? "" : "\n" + std::string(in, ' ');
        const char *comma = in < 0 ? ", " : ",";
        int next = in < 0 ? -1 : in + 2;
        switch (type) {
        case Null: return "null";
        case Bool: return flag ? "true" : "false";
        case Number: { char b[32]; snprintf(b, sizeof b, "%.15g", number); return b; }
        case String: return quote(text);
        case List: for (auto &v : list) out += (out.empty() ? "" : comma) + gap + v.dump(next); return "[" + out + end + "]";
        case Map: for (auto &[k, v] : map) out += (out.empty() ? "" : comma) + gap + quote(k) + ": " + v.dump(next); return "{" + out + end + "}";
        }
        return out;
    }
    static Json parse(const std::string &s) {
        const char *p = s.c_str();
        Json v = value(p, 0);
        if (skip(p); *p) bad();
        return v;
    }

private:
    [[noreturn]] static void bad() { throw std::runtime_error("bad request"); }
    static void skip(const char *&p) { while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++; }
    static std::string quote(const std::string &s) {
        std::string out = "\"";
        for (unsigned char c : s) {
            char b[8];
            if (c == '"' || c == '\\') (out += '\\') += c;
            else if (c < 32) snprintf(b, sizeof b, "\\u%04x", c), out += b;
            else out += c;
        }
        return out + '"';
    }
    static unsigned hex(const char *&p) {
        unsigned n = 0;
        for (int i = 0; i < 4; i++, p++) {
            if (!isxdigit((unsigned char)*p)) bad();
            n = n * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
        }
        return n;
    }
    static std::string string(const char *&p) {
        std::string out;
        for (p++; *p != '"'; ) {
            if (!*p) bad();
            if (*p != '\\') { out += *p++; continue; }
            char c = *++p;
            if (!c) bad();
            p++;
            if (c != 'u') { out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c; continue; }
            unsigned n = hex(p);
            if (n >= 0xd800 && n < 0xdc00 && p[0] == '\\' && p[1] == 'u') { p += 2; n = 0x10000 + ((n - 0xd800) << 10) + (hex(p) - 0xdc00); }
            if (n < 0x80) out += n;
            else if (n < 0x800) { out += 0xc0 | n >> 6; out += 0x80 | (n & 63); }
            else if (n < 0x10000) { out += 0xe0 | n >> 12; out += 0x80 | (n >> 6 & 63); out += 0x80 | (n & 63); }
            else { out += 0xf0 | n >> 18; out += 0x80 | (n >> 12 & 63); out += 0x80 | (n >> 6 & 63); out += 0x80 | (n & 63); }
        }
        p++;
        return out;
    }
    static Json value(const char *&p, int depth) {
        if (skip(p); depth > 20) bad();
        if (*p == '"') return string(p);
        Json v;
        if (*p == '{' || *p == '[') {
            bool map = *p++ == '{';
            v.type = map ? Map : List;
            for (skip(p); *p != (map ? '}' : ']'); skip(p)) {
                if (map) {
                    if (*p != '"') bad();
                    std::string k = string(p);
                    if (skip(p); *p++ != ':') bad();
                    v.map.emplace_back(k, value(p, depth + 1));
                } else v.list.push_back(value(p, depth + 1));
                if (skip(p); *p == ',') p++;
                else if (*p != (map ? '}' : ']')) bad();
            }
            p++;
            return v;
        }
        for (auto [word, val] : {std::pair{"true", Json(true)}, {"false", Json(false)}, {"null", Json()}})
            if (std::string w = word; w.compare(0, w.size(), p, strnlen(p, w.size())) == 0) { p += w.size(); return val; }
        char *end;
        double n = strtod(p, &end);
        if (end == p) bad();
        p = end;
        return n;
    }
};
