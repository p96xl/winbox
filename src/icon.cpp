// Runs in a sandbox: reads an .exe or .ico and writes its largest icon to stdout as PNG.
// The file comes from a sandboxed program, so every offset in it is checked.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <png.h>
#include <stdexcept>
#include <string>
#include <vector>

struct Bytes {
    const uint8_t *p;
    size_t n;
    Bytes at(size_t off, size_t len) const { if (off > n || len > n - off) throw std::runtime_error("bad offset"); return {p + off, len}; }
    Bytes from(size_t off) const { return at(off, off > n ? 0 : n - off); }
    uint32_t get(size_t off, int len) const { Bytes b = at(off, len); uint32_t v = 0; for (int i = len; i--; ) v = v << 8 | b.p[i]; return v; }
    uint32_t u16(size_t off) const { return get(off, 2); }
    uint32_t u32(size_t off) const { return get(off, 4); }
};

struct Exe {
    Bytes d;
    size_t base = 0;
    struct Section { uint32_t size, va, raw_size, raw; };
    std::vector<Section> sections;

    explicit Exe(Bytes file) : d(file) {
        size_t pe = d.u32(0x3c), opt = pe + 24;
        if (d.u32(pe) != 0x4550) throw std::runtime_error("not a program");
        for (size_t i = 0, at = opt + d.u16(pe + 20); i < d.u16(pe + 6); i++, at += 40) sections.push_back({d.u32(at + 8), d.u32(at + 12), d.u32(at + 16), d.u32(at + 20)});
        base = place(d.u32(opt + (d.u16(opt) == 0x20b ? 112 : 96) + 16));
    }
    size_t place(uint32_t va) const {
        for (auto &s : sections) if (va >= s.va && va - s.va < std::max(s.size, s.raw_size)) return size_t(va) - s.va + s.raw;
        throw std::runtime_error("bad address");
    }
    std::map<uint32_t, uint32_t> entries(uint32_t off) const {
        std::map<uint32_t, uint32_t> out;
        size_t at = base + off, n = d.u16(at + 12) + d.u16(at + 14);
        for (size_t i = 0; i < n; i++) out.emplace(d.u32(at + 16 + 8 * i), d.u32(at + 20 + 8 * i));
        return out;
    }
    Bytes leaf(uint32_t off) const {
        for (int deep = 0; off & 0x80000000; deep++) {
            auto e = entries(off & 0x7fffffff);
            if (e.empty() || deep > 4) throw std::runtime_error("bad resource");
            off = e.begin()->second;
        }
        return d.at(place(d.u32(base + off)), d.u32(base + off + 4));
    }
};

struct Icon { int w, h, bits; Bytes data; };

static Icon best(const std::vector<Icon> &all) {
    if (all.empty()) throw std::runtime_error("no icon");
    Icon b = all[0];
    for (auto &i : all) if (std::pair(i.w * i.h, i.bits) > std::pair(b.w * b.h, b.bits)) b = i;
    return b;
}

static Icon from_exe(Bytes d) {
    Exe e(d);
    auto types = e.entries(0);
    if (!types.count(3) || !types.count(14)) throw std::runtime_error("no icon");
    auto icons = e.entries(types[3] & 0x7fffffff), groups = e.entries(types[14] & 0x7fffffff);
    if (groups.empty()) throw std::runtime_error("no icon");
    // Windows shows the first group: named ones come before numbered ones, and names have the top bit set.
    auto first = groups.lower_bound(0x80000000);
    Bytes g = e.leaf((first != groups.end() ? first : groups.begin())->second);
    std::vector<Icon> all;
    for (size_t i = 0; i < g.u16(4); i++) {
        Bytes x = g.at(6 + 14 * i, 14);
        if (auto f = icons.find(x.u16(12)); f != icons.end()) all.push_back({x.p[0] ? x.p[0] : 256, x.p[1] ? x.p[1] : 256, int(x.u16(6)), e.leaf(f->second)});
    }
    return best(all);
}

static Icon from_ico(Bytes d) {
    if (d.u32(0) != 0x10000) throw std::runtime_error("not an icon");
    std::vector<Icon> all;
    for (size_t i = 0; i < d.u16(4); i++) {
        Bytes x = d.at(6 + 16 * i, 16);
        all.push_back({x.p[0] ? x.p[0] : 256, x.p[1] ? x.p[1] : 256, int(x.u16(6)), d.at(x.u32(12), x.u32(8))});
    }
    return best(all);
}

static std::vector<uint8_t> bitmap(Bytes d, uint32_t &w, uint32_t &h) {
    uint32_t head = d.u32(0), bits = d.u16(14), colours = d.u32(32);
    w = d.u32(4); h = d.u32(8) / 2;         // twice the height: a mask follows the picture
    if (head < 40 || !w || !h || w > 1024 || h > 1024 || d.u32(16) || (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32)) throw std::runtime_error("unknown picture");
    if (bits <= 8 && (!colours || colours > 256)) colours = 1u << bits;
    if (bits > 8) colours = 0;
    Bytes palette = d.at(head, colours * 4), rest = d.from(head + colours * 4);
    size_t row = (size_t(w) * bits + 31) / 32 * 4, mask_row = (size_t(w) + 31) / 32 * 4;
    Bytes px = rest.at(0, row * h), mask = rest.from(row * h);
    bool masked = mask.n >= mask_row * h, alpha = false;
    std::vector<uint8_t> out(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *line = px.p + (h - 1 - y) * row, *c;
            uint8_t *o = &out[(size_t(y) * w + x) * 4];
            if (bits <= 8) {
                uint32_t i = line[x * bits / 8] >> (8 - bits - x * bits % 8) & ((1u << bits) - 1);
                c = palette.at(i * 4, 4).p;
            } else c = line + x * bits / 8;
            o[0] = c[2]; o[1] = c[1]; o[2] = c[0]; o[3] = bits == 32 ? c[3] : 255;
            alpha |= bits == 32 && c[3];
        }
    if (!alpha) for (size_t i = 0; i < size_t(w) * h; i++) {        // see-through parts come from the mask
        size_t x = i % w, y = i / w;
        out[i * 4 + 3] = masked && mask.p[(h - 1 - y) * mask_row + x / 8] >> (7 - x % 8) & 1 ? 0 : 255;
    }
    return out;
}

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    f.seekg(0, std::ios::end);
    std::string raw(std::min<long>(f.tellg(), 300 << 20), '\0');
    f.seekg(0);
    f.read(raw.data(), raw.size());
    Bytes d{(const uint8_t *)raw.data(), raw.size()};
    Icon icon = d.u16(0) == 0x5a4d ? from_exe(d) : from_ico(d);
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    std::vector<uint8_t> px;
    if (icon.data.n > 8 && !memcmp(icon.data.p, "\x89PNG", 4)) {
        if (!png_image_begin_read_from_memory(&img, icon.data.p, icon.data.n) || img.width > 1024 || img.height > 1024) return 1;
        img.format = PNG_FORMAT_RGBA;
        px.resize(PNG_IMAGE_SIZE(img));
        if (!png_image_finish_read(&img, nullptr, px.data(), 0, nullptr)) return 1;
    } else {
        px = bitmap(icon.data, img.width, img.height);
        img.format = PNG_FORMAT_RGBA;
    }
    return png_image_write_to_stdio(&img, stdout, 0, px.data(), 0, nullptr) ? 0 : 1;
} catch (const std::exception &e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
}
