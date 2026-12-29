// SPDX-License-Identifier: GPL-2.0-or-later
// 2026-12-26: Bloodborne's effects (item lights, blood echoes, fire, fog, dust) are drawn as patches: one point per
// sprite, a hull shader that passes the point on with fixed factors, and a domain shader that builds the sprite's
// corners. The Dozen driver has no tessellation, and the draws were left out without a word. Here the domain shader
// becomes a geometry shader: the same code, called once for every corner of the fixed pattern.
// Only pass-through hull shaders with constant factors on the quad domain; anything else is left out as before, but
// says so once.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace PatchSprites {
using u32 = std::uint32_t;
using Words = std::vector<u32>;

struct Hull {
    std::string why;               // empty: usable
    std::array<float, 4> outer{};  // u=0, v=0, u=1, v=1
    std::array<float, 2> inner{};  // along u, along v
    u32 points{};                  // control points out
};

struct Module {
    std::span<const u32> w;
    std::unordered_map<u32, size_t> def;                // id -> position of its instruction
    std::unordered_map<u32, u32> builtin;               // id -> BuiltIn
    std::unordered_set<u32> patch;                      // ids decorated Patch
    std::vector<u32> outputs, inputs;                   // variables
    size_t entry{}, first_function{};
    bool good{};

    u32 op(size_t i) const { return w[i] & 0xffff; }
    u32 len(size_t i) const { return w[i] >> 16; }
    u32 at(u32 id, u32 k) const { return w[def.at(id) + k]; }
    bool is(u32 id, u32 code) const { const auto f = def.find(id); return f != def.end() && op(f->second) == code; }

    explicit Module(std::span<const u32> words) : w(words) {
        if (w.size() < 6 || w[0] != 0x07230203) return;
        for (size_t i = 5; i < w.size(); i += len(i)) {
            if (!len(i) || len(i) > w.size() - i) return;
            switch (op(i)) {
            case 15: entry = i; break;
            case 71:
                if (len(i) >= 4 && w[i + 2] == 11) builtin[w[i + 1]] = w[i + 3];
                if (w[i + 2] == 15) patch.insert(w[i + 1]);
                break;
            case 19: case 20: case 21: case 22: case 23: case 28: case 30: case 32: case 33: // types: result first
                def[w[i + 1]] = i; break;
            case 59:
                def[w[i + 2]] = i;
                if (w[i + 3] == 1) inputs.push_back(w[i + 2]);
                if (w[i + 3] == 3) outputs.push_back(w[i + 2]);
                break;
            case 43: case 44: case 61: case 65: def[w[i + 2]] = i; break; // constant, composite, load, access chain
            case 54:
                def[w[i + 2]] = i;
                if (!first_function) first_function = i;
                break;
            default: break;
            }
        }
        good = entry && first_function;
    }
    bool Number(u32 id, float& f) const {
        if (!is(id, 43) || !is(at(id, 1), 22) || at(at(id, 1), 2) != 32) return false;
        const u32 bits = at(id, 3); std::memcpy(&f, &bits, 4); return true;
    }
    bool Index(u32 id, u32& v) const {
        if (!is(id, 43) || !is(at(id, 1), 21)) return false;
        v = at(id, 3); return true;
    }
    u32 Components(u32 type) const {
        if (is(type, 23)) return at(type, 3) * Components(at(type, 2));
        if (is(type, 28)) { u32 n{}; return Index(at(type, 3), n) ? n * Components(at(type, 2)) : 0; }
        return 1;
    }
};

inline Hull ReadHull(std::span<const u32> words) {
    Hull h; const Module m(words);
    if (!m.good || m.w[m.entry + 1] != 1) { h.why = "no hull shader"; return h; }
    unsigned have = 0;
    for (size_t i = 5; i < m.w.size(); i += m.len(i)) {
        if (m.op(i) == 16 && m.w[i + 2] == 26) h.points = m.w[i + 3];
        if (m.op(i) != 62) continue;
        const u32 to = m.w[i + 1], value = m.w[i + 2];
        if (!m.is(to, 65)) { h.why = "stores to something else"; return h; }
        const size_t chain = m.def.at(to); const u32 base = m.w[chain + 3];
        const auto b = m.builtin.find(base);
        if (b != m.builtin.end() && (b->second == 11 || b->second == 12)) {
            u32 k{}; float f{};
            if (m.len(chain) != 5 || !m.Index(m.w[chain + 4], k) || !m.Number(value, f) || k >= (b->second == 11 ? 4u : 2u)) {
                h.why = "factors that are not fixed"; return h;
            }
            if (b->second == 11) { h.outer[k] = f; have |= 1u << k; } else { h.inner[k] = f; have |= 16u << k; }
            continue;
        }
        if (m.patch.contains(base)) continue;       // copies of the factors; a domain shader that reads them is refused
        // out[this point][attribute][component] = in[this point][attribute][component]
        if (!m.is(value, 61) || !m.is(m.at(value, 3), 65)) { h.why = "changes the points"; return h; }
        const size_t from = m.def.at(m.at(value, 3));
        const auto mine = [&](u32 id) {
            if (!m.is(id, 61)) return false;
            const auto v = m.builtin.find(m.at(id, 3)); return v != m.builtin.end() && v->second == 8;
        };
        u32 a{}, c{}, a2{}, c2{};
        if (m.len(chain) != 7 || m.len(from) != 7 || !mine(m.w[chain + 4]) || !mine(m.w[from + 4]) ||
            !m.Index(m.w[chain + 5], a) || !m.Index(m.w[from + 5], a2) || !m.Index(m.w[chain + 6], c) ||
            !m.Index(m.w[from + 6], c2) || a != a2 || c != c2) { h.why = "changes the points"; return h; }
    }
    if (have != 63) h.why = "missing factors";
    return h;
}

using Point = std::array<float, 2>;
using Strips = std::vector<std::vector<Point>>;

/// The triangles D3D and Vulkan make of the quad domain, clockwise with u to the right and v down.
inline Strips Pattern(const Hull& h, u32 most_vertices, bool& exact) {
    const auto whole = [](float f) { return u32(std::clamp(std::ceil(f), 1.0f, 64.0f)); };
    for (const float f : h.outer) if (!(f > 0.0f)) return {};      // the patch is not drawn at all
    const std::array<u32, 4> o{whole(h.outer[0]), whole(h.outer[1]), whole(h.outer[2]), whole(h.outer[3])};
    const std::array<u32, 2> in{whole(h.inner[0]), whole(h.inner[1])};
    exact = true;
    if (o == std::array<u32, 4>{1, 1, 1, 1} && in == std::array<u32, 2>{1, 1}) return {{{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
    const auto fan = [&](std::array<u32, 4> n) {        // an inner factor of 1 becomes 2 next to a split edge: one middle point
        std::vector<Point> rim;
        for (u32 k = 0; k < n[1]; ++k) rim.push_back({float(k) / n[1], 0});
        for (u32 k = 0; k < n[2]; ++k) rim.push_back({1, float(k) / n[2]});
        for (u32 k = 0; k < n[3]; ++k) rim.push_back({1 - float(k) / n[3], 1});
        for (u32 k = 0; k < n[0]; ++k) rim.push_back({0, 1 - float(k) / n[0]});
        Strips s;
        for (size_t k = 0; k < rim.size(); k += 2) {
            s.push_back({rim[k], rim[(k + 1) % rim.size()], {0.5f, 0.5f}});
            if (k + 1 < rim.size()) s.back().push_back(rim[(k + 2) % rim.size()]);
        }
        return s;
    };
    const auto count = [](const Strips& s) { size_t n = 0; for (const auto& x : s) n += x.size(); return n; };
    if (in[0] <= 2 && in[1] <= 2) {
        auto s = fan(o);
        if (count(s) <= most_vertices) return s;
    }
    exact = false;                                      // finer than this file knows: an even grid as fine as fits
    u32 nu = std::max({o[1], o[3], in[0]}), nv = std::max({o[0], o[2], in[1]});
    while (nv * (nu + 1) * 2 > most_vertices && (nu > 1 || nv > 1)) { if (nu >= nv) --nu; else --nv; }
    Strips s;
    for (u32 y = 0; y < nv; ++y) {
        auto& x = s.emplace_back();
        for (u32 k = 0; k <= nu; ++k) { x.push_back({float(k) / nu, float(y) / nv}); x.push_back({float(k) / nu, float(y + 1) / nv}); }
    }
    // rows of (top, bottom) pairs wind the other way than the fan: swap the first two of each pair
    for (auto& x : s) for (size_t k = 0; k + 1 < x.size(); k += 2) std::swap(x[k], x[k + 1]);
    return s;
}

/// The domain shader `words` as a geometry shader; empty with `why` set when it cannot be.
inline Words Convert(std::span<const u32> words, const Hull& h, std::string& why, std::string* note = nullptr) {
    const Module m(words);
    const auto no = [&](const char* text) { why = text; return Words{}; };
    if (!h.why.empty()) { why = h.why; return {}; }
    if (!m.good || m.w[m.entry + 1] != 2) return no("no domain shader");
    if (m.w[1] < 0x00010400) return no("old SPIR-V");
    if (!h.points || h.points > 4) return no("more than 4 points in a patch");
    u32 coord = 0, points = 0;
    for (const u32 v : m.inputs) {
        if (m.patch.contains(v)) return no("reads patch values");
        const auto b = m.builtin.find(v);
        if (b == m.builtin.end()) { if (points) return no("two point inputs"); points = v; }
        else if (b->second == 13) coord = v;
        else if (b->second != 7) return no("an unknown input");
    }
    if (!coord || !points) return no("no points or no position in the patch");
    bool quads = false, reversed = false;
    for (size_t i = 5; i < m.first_function; i += m.len(i)) if (m.op(i) == 16) {
        if (m.w[i + 2] == 24) quads = true;
        if (m.w[i + 2] == 5) reversed = true;
        if (m.w[i + 2] == 10) return no("point mode");
    }
    if (!quads) return no("not the quad domain");
    u32 components = 0;
    for (const u32 v : m.outputs) components += m.Components(m.at(m.at(v, 1), 3));
    bool exact = false;
    Hull seen = h;                                      // the other winding: the same pattern mirrored along the diagonal
    if (reversed) seen = {.outer = {h.outer[1], h.outer[0], h.outer[3], h.outer[2]}, .inner = {h.inner[1], h.inner[0]}, .points = h.points};
    auto strips = Pattern(seen, std::min(1024u / std::max(components, 1u), 256u), exact);
    if (reversed) for (auto& s : strips) for (auto& p : s) std::swap(p[0], p[1]);
    if (strips.empty()) return no("never drawn");
    size_t vertices = 0; for (const auto& s : strips) vertices += s.size();
    if (vertices * components > 1024) return no("too many outputs");

    const u32 old_main = m.w[m.entry + 2];
    const u32 vec3 = m.at(m.at(coord, 1), 3), f32 = m.at(vec3, 2);
    const u32 rows = m.at(m.at(points, 1), 3);
    if (!m.is(vec3, 23) || !m.is(rows, 28) || !m.is(old_main, 54)) return no("unexpected types");
    const u32 u32_type = m.at(m.at(rows, 3), 1), void_type = m.at(old_main, 1), main_type = m.at(old_main, 4);
    u32 next = m.w[3];
    const u32 main_id = next++, length = next++, private_vec3 = next++, private_f32 = next++;
    Words out(m.w.begin(), m.w.begin() + 5);
    const auto put = [&](u32 code, std::initializer_list<u32> args) {
        out.push_back(u32(args.size() + 1) << 16 | code); out.insert(out.end(), args);
    };
    std::map<u32, u32> number; std::map<std::pair<u32, u32>, u32> place;
    const auto bits = [](float f) { u32 b; std::memcpy(&b, &f, 4); return b; };
    bool modes = false;
    for (size_t i = 5; i < m.w.size(); i += m.len(i)) {
        const u32 code = m.op(i), n = m.len(i);
        const auto copy = [&] { out.insert(out.end(), m.w.begin() + i, m.w.begin() + i + n); };
        if (i == m.first_function) {
            for (const auto& s : strips) for (const auto& p : s) for (const float f : {p[0], p[1], 0.0f})
                if (!number.contains(bits(f))) { number[bits(f)] = next; put(43, {f32, next++, bits(f)}); }
            for (const auto& s : strips) for (const auto& p : s) if (!place.contains({bits(p[0]), bits(p[1])})) {
                place[{bits(p[0]), bits(p[1])}] = next;
                put(44, {vec3, next++, number[bits(p[0])], number[bits(p[1])], number[0]});
            }
        }
        if (code == 17 && m.w[i + 1] == 3) { put(17, {2}); continue; }                    // Tessellation -> Geometry
        if (code == 15) { copy(); out[out.size() - n + 1] = 3; out[out.size() - n + 2] = main_id; continue; }
        if (code == 16 || code == 331) {
            if (!modes) {
                modes = true;
                put(16, {main_id, 0, 1});                                                   // one invocation
                put(16, {main_id, std::array<u32, 4>{19, 20, 22, 21}[h.points - 1]});       // points, lines, triangles, 4 points
                put(16, {main_id, 26, u32(vertices)});
                put(16, {main_id, 29});                                                     // triangle strips
            }
            const u32 mode = m.w[i + 2];
            if (code == 16 && ((mode >= 1 && mode <= 5) || mode == 22 || mode == 24 || mode == 25)) continue;
            copy(); out[out.size() - n + 1] = main_id; continue;
        }
        if (code == 71 && m.w[i + 1] == coord) continue;                                     // no longer a built-in
        if (code == 28 && m.w[i + 1] == rows) { put(43, {u32_type, length, h.points}); put(28, {rows, m.w[i + 2], length}); continue; }
        if (code == 59 && m.w[i + 2] == coord) {
            put(32, {private_vec3, 6, vec3}); put(32, {private_f32, 6, f32}); put(59, {private_vec3, coord, 6}); continue;
        }
        if (code == 65 && m.w[i + 3] == coord) { copy(); out[out.size() - n + 1] = private_f32; continue; }
        copy();
    }
    put(54, {void_type, main_id, 0, main_type});
    put(248, {next++});
    for (const auto& s : strips) {
        for (const auto& p : s) {
            for (const u32 v : m.outputs) if (m.len(m.def.at(v)) == 5) put(62, {v, m.at(v, 4)});       // its starting value again
            put(62, {coord, place[{bits(p[0]), bits(p[1])}]});
            put(57, {void_type, next++, old_main});
            out.push_back(1u << 16 | 218);
        }
        out.push_back(1u << 16 | 219);
    }
    out.push_back(1u << 16 | 253);
    out.push_back(1u << 16 | 56);
    out[3] = next;
    if (note) {
        char text[160];
        std::snprintf(text, sizeof(text), "points=%u outer=%g,%g,%g,%g inner=%g,%g vertices=%zu outputs=%u exact=%d reversed=%d", h.points,
                      h.outer[0], h.outer[1], h.outer[2], h.outer[3], h.inner[0], h.inner[1], vertices, components, int(exact), int(reversed));
        *note = text;
    }
    return out;
}
} // namespace PatchSprites
