#include "patch_sprites.h"
#include <cstdlib>
namespace PatchSprites {
namespace {
std::mutex lock;
std::unordered_map<std::uint64_t, Words> code;
struct Made { Words geometry; u32 points{}; };
std::map<std::pair<std::uint64_t, std::uint64_t>, Made> made;
Made& Make(std::uint64_t hull, std::uint64_t domain, std::uint64_t hull_hash, std::uint64_t domain_hash) {
    const auto [it, first] = made.try_emplace({hull, domain});
    if (first) {
        std::string why = "their code is not known", note;
        const auto h = code.find(hull), d = code.find(domain);
        if (h != code.end() && d != code.end()) {
            const auto read = ReadHull(h->second);
            it->second.points = read.points;
            it->second.geometry = Convert(d->second, read, why, &note);
        }
        const bool ok = !it->second.geometry.empty();
        std::printf("XsPatch527 hull=%08x domain=%08x %s %s\n", u32(hull_hash), u32(domain_hash), ok ? "drawn" : "LEFT OUT:",
                    ok ? note.c_str() : why.c_str());
    }
    return it->second;
}
} // namespace
bool Enabled() {
    static const bool on = [] { const char* v = std::getenv("XS_PATCH_SPRITES"); return !v || v[0] != '0'; }();
    return on;
}
void Keep(std::uint64_t module, std::span<const u32> words) {
    for (size_t i = 5; i < words.size(); i += words[i] >> 16) {
        if (!(words[i] >> 16)) return;
        if ((words[i] & 0xffff) != 15) continue;
        if (words[i + 1] == 1 || words[i + 1] == 2) {
            std::scoped_lock guard{lock};
            code[module].assign(words.begin(), words.end());
        }
        return;
    }
}
bool Usable(std::uint64_t hull, std::uint64_t domain, u32 points, std::uint64_t hull_hash, std::uint64_t domain_hash) {
    std::scoped_lock guard{lock};
    const auto& m = Make(hull, domain, hull_hash, domain_hash);
    return !m.geometry.empty() && m.points == points;
}
Words Geometry(std::uint64_t hull, std::uint64_t domain) {
    std::scoped_lock guard{lock};
    return Make(hull, domain, 0, 0).geometry;
}
} // namespace PatchSprites
