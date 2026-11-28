#pragma once

#include <cstdint>
#include <cstring>
#include "externals/pml/pokepara/CoreParam.h"
#include "externals/pml/personal/PersonalSystem.h"

// Phase 2A.1: read a private encrypted snapshot. The v2.0.2 executable
// uses personalRnd as the seed for a 16-bit LCG XOR and sums all 160 words.
namespace za_party_stats {
using pml::pokepara::Accessor;
using pml::pokepara::CoreData;
using pml::pokepara::CalcData;
using pml::pokepara::CoreParam;
static_assert(sizeof(CoreData) == 0x148);
static_assert(sizeof(CalcData) == 0x10);

struct Stats {
    int iv[6]{};
    int ev[6]{};
    int natureMint{};
    int level{};
    bool shiny{};
    bool alpha{};
};
struct Snapshot {
    CoreData raw{};
    CoreData decoded{};
    CalcData calc{};
};

inline void copy_live(void* dst, const void* src, size_t n) {
    auto* out = static_cast<unsigned char*>(dst);
    auto* in = static_cast<const volatile unsigned char*>(src);
    for (size_t i = 0; i < n; ++i) out[i] = in[i];
}
inline bool read_flag(const bool* p) {
    return *reinterpret_cast<const volatile bool*>(p);
}
inline void xor_words(void* bytes, size_t n, uint32_t seed) {
    auto* p = static_cast<unsigned char*>(bytes);
    for (size_t i = 0; i + 1 < n; i += 2) {
        seed = seed * 0x41c64e6du + 0x6073u;
        uint16_t v = uint16_t(p[i] | (uint16_t(p[i+1]) << 8));
        v ^= uint16_t(seed >> 16);
        p[i] = uint8_t(v);
        p[i+1] = uint8_t(v >> 8);
    }
}
inline uint16_t checksum(const CoreData& core) {
    const auto* p = reinterpret_cast<const unsigned char*>(core.blocks);
    uint32_t sum = 0;
    for (size_t i = 0; i < sizeof(core.blocks); i += 2)
        sum += uint16_t(p[i] | (uint16_t(p[i+1]) << 8));
    return uint16_t(sum);
}
inline bool decode(const CoreData& raw, CoreData& decoded) {
    if (raw.badEgg) return false;
    decoded = raw;
    xor_words(decoded.blocks, sizeof(decoded.blocks), decoded.personalRnd);
    return checksum(decoded) == raw.checksum;
}
inline bool snapshot(Accessor* acc, Snapshot& out) {
    if (!acc || !acc->coreData || !acc->calcData) return false;
    auto* core = acc->coreData;
    auto* calc = acc->calcData;
    if (read_flag(&acc->isFastMode) || !read_flag(&acc->isEncoded)) return false;
    Snapshot tmp{};
    CoreData second{};
    CalcData calcSecond{};
    copy_live(&tmp.raw, core, sizeof(tmp.raw));
    copy_live(&tmp.calc, calc, sizeof(tmp.calc));
    copy_live(&second, core, sizeof(second));
    copy_live(&calcSecond, calc, sizeof(calcSecond));
    if (acc->coreData != core || acc->calcData != calc ||
        read_flag(&acc->isFastMode) || !read_flag(&acc->isEncoded) ||
        std::memcmp(&tmp.raw, &second, sizeof(second)) != 0 ||
        std::memcmp(&tmp.calc, &calcSecond, sizeof(calcSecond)) != 0 ||
        !decode(tmp.raw, tmp.decoded)) return false;
    xor_words(&tmp.calc, sizeof(tmp.calc), tmp.raw.personalRnd);
    out = tmp;
    return true;
}
// v2.0.2 native IsRare (0x00e5d1e8) and color correction
// (0x00e5d200 / 0x00e5d21c). Only colorRnd changes, never personalRnd.
inline bool is_shiny(uint32_t id, uint32_t color) {
    const uint32_t x = id ^ color;
    return ((x & 0xfff0u) ^ (x >> 16)) < 16u;
}
inline uint32_t shiny_color(uint32_t id, uint32_t color, bool want) {
    if (is_shiny(id, color) == want) return color;
    if (!want) return color ^ 0x10000000u;
    return (color & 0xffffu) | (((id ^ (id >> 16) ^ color) & 0xffffu) << 16);
}
inline Stats read_stats(Snapshot& snap) {
    auto& core = snap.decoded;
    auto& a = core.GetCoreDataBlockA();
    auto& b = core.GetCoreDataBlockB();
    Stats s{{int(b.ivHp), int(b.ivAtk), int(b.ivDef), int(b.ivSpd), int(b.ivSpAtk), int(b.ivSpDef)}, {}};
    for (int j = 0; j < 6; ++j) s.ev[j] = a.ev[j];
    s.natureMint = a.natureMint;
    s.level = snap.calc.level;
    s.shiny = is_shiny(a.id, a.colorRnd);
    s.alpha = a.isOybn;
    return s;
}
inline bool valid(const Stats& s) {
    for (int j = 0; j < 6; ++j) {
        if (s.iv[j] < 0 || s.iv[j] > 31 || s.ev[j] < 0 || s.ev[j] > 252) return false;
    }
    return s.natureMint >= 0 && s.natureMint < 25 && s.level >= 1 && s.level <= 100;
}
inline bool equal(const Stats& a, const Stats& b) {
    for (int j=0; j<6; ++j) if (a.iv[j] != b.iv[j] || a.ev[j] != b.ev[j]) return false;
    return a.natureMint == b.natureMint && a.level == b.level && a.shiny == b.shiny && a.alpha == b.alpha;
}
inline void write_stats(CoreData& core, const Stats& s, uint32_t exp, uint32_t color) {
    auto& a = core.GetCoreDataBlockA();
    auto& b = core.GetCoreDataBlockB();
    b.ivHp = s.iv[0]; b.ivAtk = s.iv[1]; b.ivDef = s.iv[2];
    b.ivSpd = s.iv[3]; b.ivSpAtk = s.iv[4]; b.ivSpDef = s.iv[5];
    for (int j = 0; j < 6; ++j) a.ev[j] = uint8_t(s.ev[j]);
    a.natureMint = uint8_t(s.natureMint);
    a.exp = exp;
    a.colorRnd = color;
    a.isOybn = s.alpha;
}

// Do not call while battling/loading. Native fast-mode is NOT a lock held
// across these calls. Minimize the live window, never render or call other
// game routines inside it, and fail closed if the source has changed.
inline const char* commit(CoreParam::instance* pp, Snapshot& before, const Stats& draft) {
    if (!pp || !pp->fields.m_accessor || !valid(draft)) return "Invalid draft; not applied.";
    auto* acc = pp->fields.m_accessor;
    Snapshot current{};
    if (!snapshot(acc, current) || std::memcmp(&before.raw, &current.raw, sizeof(CoreData)) != 0 ||
        before.calc.level != current.calc.level)
        return "Pokemon data changed or busy. Reload first.";
    if (current.decoded.GetCoreDataBlockB().egg) return "Eggs are read-only.";
    if (equal(read_stats(current), draft)) return "No changes.";
    const auto& a = current.decoded.GetCoreDataBlockA();
    uint32_t exp = a.exp;
    // UpdateCalcDatas computes the level from species/form/experience itself.
    // No direct level write or native call within our live edit window.
    if (draft.level != current.calc.level) {
        if (a.monsno < 1 || a.monsno > 1025 || a.formno > 27 ||
            !pml::personal::PersonalSystem::CheckPokeExist(a.monsno, a.formno))
            return "Invalid species/form; level not applied.";
        const int minExp = pml::personal::PersonalSystem::GetMinExp(a.monsno, a.formno, draft.level);
        if (minExp < 0 || (draft.level > 1 && minExp == 0)) return "Invalid experience; not applied.";
        exp = uint32_t(minExp);
    }
    const uint32_t color = shiny_color(a.id, a.colorRnd, draft.shiny);
    CoreData expected = current.decoded;
    write_stats(expected, draft, exp, color);
    // Native EXP lookup can take time; recheck the live source before writing.
    Snapshot fresh{};
    if (!snapshot(acc, fresh) || std::memcmp(&current.raw, &fresh.raw, sizeof(CoreData)) != 0 ||
        current.calc.level != fresh.calc.level) return "Pokemon changed before apply. Reload.";
    auto* core = acc->coreData;
    if (read_flag(&acc->isFastMode) || !read_flag(&acc->isEncoded)) return "Accessor busy; not applied.";
    acc->StartFastMode();
    bool written = false;
    if (acc->coreData == core && read_flag(&acc->isFastMode) && !read_flag(&acc->isEncoded) &&
        !core->badEgg && std::memcmp(core, &current.decoded, sizeof(CoreData)) == 0) {
        write_stats(*core, draft, exp, color);
        written = true;
    }
    acc->EndFastMode();
    if (!written) return "Accessor changed during apply. Stop editing; reload.";
    Snapshot after{};
    if (!snapshot(acc, after) || std::memcmp(after.decoded.blocks, expected.blocks, sizeof(expected.blocks)) != 0 ||
        after.raw.personalRnd != before.raw.personalRnd)
        return "Verification failed/busy. DO NOT save; reload backup.";
    // Recalculate only after leaving fast mode; native getters can now use
    // the normal game encryption/locking paths.
    pp->UpdateCalcDatas(true);
    Snapshot recalculated{};
    if (!snapshot(acc, recalculated) || recalculated.raw.personalRnd != before.raw.personalRnd ||
        recalculated.decoded.GetCoreDataBlockA().monsno != before.decoded.GetCoreDataBlockA().monsno ||
        recalculated.decoded.GetCoreDataBlockA().formno != before.decoded.GetCoreDataBlockA().formno ||
        recalculated.decoded.GetCoreDataBlockB().egg || !equal(read_stats(recalculated), draft) ||
        recalculated.decoded.GetCoreDataBlockA().exp != exp ||
        recalculated.decoded.GetCoreDataBlockA().colorRnd != color)
        return "Post-recalc verification failed/busy. DO NOT save; reload backup.";
    return nullptr;
}
} // namespace za_party_stats
