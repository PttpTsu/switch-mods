#include <hook_util.h>
#include <hk/hook/Trampoline.h>
#include <hk/diag/diag.h>
#include <hk/ro/RoUtil.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <logger/logger.h>
#include "externals/cmn/GameData.h"
#include "externals/pml/battle/Exp.h"
#include "externals/pml/Capture.h"
#include "externals/pml/pokepara/InitialSpec.h"
#include "externals/pml/pokepara/CalcTool.h"
#include "externals/ik/TrainerComponent.h"
#include "party_stats_safe.h"

// Settings
static bool isMustCapture = false;
static bool isExpShareOn = true;
static int expMultiplier = 1;
static bool expMultiplierInvert = false;
static bool alwaysMaxEnergy = false;

void setIsMustCapture(bool value) {
    isMustCapture = value;
}

void setIsExpShareOn(bool value) {
    isExpShareOn = value;
}

void setExpMultiplier(int value) {
    expMultiplier = value;
}

void setExpMultiplierInvert(bool value) {
    expMultiplierInvert = value;
}

void setAlwaysMaxEnergy(bool value) {
    alwaysMaxEnergy = value;
}

PokemonData s_dataForEncounter = {};

HkTrampoline<void, pml::Capture*> CaptureHook = hk::hook::trampoline([](pml::Capture* param_1) {
    CaptureHook.orig(param_1);

    if (isMustCapture) {
        param_1->m_result.isCaptured = true;
        param_1->m_result.yureCount = 3;
        for (float & i : param_1->m_result.m_indicator) {
            i = 1.0;
        }
    }
});

HkTrampoline<void, pml::battle::Exp::CalcResult*, pml::battle::Exp::CalcParam*> ExpCalcHook = hk::hook::trampoline([](pml::battle::Exp::CalcResult* result, pml::battle::Exp::CalcParam* param) {
    ExpCalcHook.orig(result, param);
    if (!param->didFight && !isExpShareOn) {
        result->exp = 0;
    } else {
        if (expMultiplier == 0) {
            result->exp = 0;
        } else {
            if (expMultiplierInvert) {
                auto expf = (float)result->exp;
                result->exp = (int)(expf / (float)expMultiplier);
            } else {
                result->exp *= expMultiplier;
            }
        }
    }
});

HkTrampoline<void, pml::pokepara::InitialSpec*> ChangeEncounterHook = hk::hook::trampoline([](pml::pokepara::InitialSpec* spec) {
    spec->rareTryCount *= s_dataForEncounter.shinyMultiplier;
    ChangeEncounterHook.orig(spec);
    if (s_dataForEncounter.forceShiny) {
        spec->colorRnd = pml::pokepara::CalcTool::CorrectColorRndForRare(spec->id, spec->colorRnd);
    }
    if (s_dataForEncounter.forceAlpha) {
        spec->oybn = true;
        spec->attributeScaling = 0xFF;
        spec->ev[0] = 0xFC;
        spec->level = std::min(spec->level + 10, 100);  // This seems to be loaded from romfs, but I cba to write parsing for that mess
        for (int i = 0; i < 6; i++) {  // This is also loaded from romfs but uses this logic as fallback
            spec->iv[i] = 0x1F;
        }
    }
    if (s_dataForEncounter.forceModify) {
        spec->monsNo = s_dataForEncounter.species;
        spec->formNo = s_dataForEncounter.form;
        spec->level = s_dataForEncounter.level;
        spec->sex = s_dataForEncounter.sex;
        spec->nature = s_dataForEncounter.nature;
        spec->natureMint = s_dataForEncounter.nature;
        spec->abilityIndex = s_dataForEncounter.ability;
        for (int i = 0; i < 6; i++) {
            spec->iv[i] = s_dataForEncounter.iv[i];
            spec->ev[i] = s_dataForEncounter.ev[i];
        }
    }
});

HkTrampoline<void, ik::TrainerComponent*, float> MegaEnergySetHook = hk::hook::trampoline([](ik::TrainerComponent* param_1, float param_2){
    if (alwaysMaxEnergy) {
        MegaEnergySetHook.orig(param_1, param_1->m_megaEnergyMax);
    } else {
        MegaEnergySetHook.orig(param_1, param_2);
    }
});

// Phase 2A: refill HP on the shared native setter for verified party members.
// Do not patch the serialized CoreDataBlockB write (that would redirect it).
namespace {
    constexpr uintptr_t kDamageEntry = 0x00E420C0;
    constexpr uintptr_t kDamageSubtract = 0x00E42148;
    constexpr uintptr_t kDamageTail = 0x00E42160;
    constexpr uintptr_t kOriginalHpWrite = 0x00E52008;
    constexpr uintptr_t kHpSetterEntry = 0x00E51EC0;
    constexpr uintptr_t kHpGetterEntry = 0x00E48820;
    using NativeHpGetter = uint32_t (*)(pml::pokepara::Accessor*);
    NativeHpGetter nativeHpGetter = nullptr;
    constexpr uintptr_t kHpAbsoluteEntry = 0x00733450;
    constexpr uintptr_t kHpIncreaseEntry = 0x00A6D594;
    constexpr uintptr_t kHpRefreshEntry = 0x00619490;
    constexpr unsigned char kBuildId[16] = {
        0xB1, 0xF1, 0x2F, 0xD9, 0x19, 0xEA, 0xE8, 0x6A,
        0xB8, 0xA9, 0x78, 0x31, 0x76, 0x77, 0xE6, 0x4B
    };
    bool hpProtection = false;
    bool hpHookReady = false;
    bool checkingParty = false;
    const char* hpHookStatus = "not initialized";
    // Diagnostic counters only: do not change the damage/ownership rules.
    uint32_t hpDiagCalls = 0;
    uint32_t hpDiagNonzero = 0;
    uint32_t hpDiagMatched = 0;
    uint32_t hpDiagUnmatched = 0;
    uint32_t hpSetterCalls = 0;
    uint32_t hpSetterZero = 0;
    bool hpSetterReady = false;

    // Compare pointer values only. Sample the party once, on the UI thread
    // when the user enables tracing outside battle. Never dereference saved
    // pointers in the HP hooks. A match is evidence, not ownership proof.
    uintptr_t tracedPartyParam[6]{};
    uintptr_t tracedPartyAccessor[6]{};
    struct PathTrace { uint32_t calls, matches, zeros, matchZeros; };
    PathTrace setterTrace{}, absoluteTrace{}, increaseTrace{}, refreshTrace{};
    uint32_t hpGuardCandidates = 0;
    uint32_t hpGuardBlocked = 0;
    uint32_t hpGuardSkipped = 0;
    uint32_t hpGuardNativeReads = 0;
    uint32_t hpGuardReadFailures = 0;

    void resetPathTrace(PathTrace& t) {
        __atomic_store_n(&t.calls, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&t.matches, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&t.zeros, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&t.matchZeros, 0u, __ATOMIC_RELAXED);
    }

    void samplePartyForTrace() {
        for (int i = 0; i < 6; ++i) {
            __atomic_store_n(&tracedPartyParam[i], uintptr_t{0}, __ATOMIC_RELAXED);
            __atomic_store_n(&tracedPartyAccessor[i], uintptr_t{0}, __ATOMIC_RELAXED);
        }
        auto party = cmn::GameData::GetPlayerParty();
        if (!party.m_ptr || !party.m_ptr->vtable || !party.m_ptr->vtable->GetMemberPtr) {
            hk::diag::logLine("Phase2A HP path: party unavailable");
            return;
        }
        for (int i = 0; i < 6; ++i) {
            auto member = party.m_ptr->GetMemberPtr(i);
            if (!member.m_ptr || !member.m_ptr->fields.m_pp) continue;
            auto* pp = member.m_ptr->fields.m_pp;
            auto* core = pp->castTo<pml::pokepara::CoreParam>();
            if (!core || !core->fields.m_accessor) continue;
            const auto param = reinterpret_cast<uintptr_t>(pp);
            const auto accessor = reinterpret_cast<uintptr_t>(core->fields.m_accessor);
            __atomic_store_n(&tracedPartyParam[i], param, __ATOMIC_RELAXED);
            __atomic_store_n(&tracedPartyAccessor[i], accessor, __ATOMIC_RELAXED);
            hk::diag::logLine("Phase2A HP path party slot=%d param=0x%zx accessor=0x%zx", i,
                static_cast<size_t>(param), static_cast<size_t>(accessor));
        }
    }

    void tracePath(PathTrace& t, const char* name, const void* self, uint32_t arg,
                   bool isAccessor, bool hasArg) {
        if (!__atomic_load_n(&hpProtection, __ATOMIC_ACQUIRE)) return;
        const auto call = __atomic_add_fetch(&t.calls, 1u, __ATOMIC_RELAXED);
        int slot = -1;
        const auto ptr = reinterpret_cast<uintptr_t>(self);
        if (ptr) {
            for (int i = 0; i < 6; ++i) {
                const auto saved = __atomic_load_n(isAccessor ? &tracedPartyAccessor[i] :
                    &tracedPartyParam[i], __ATOMIC_RELAXED);
                if (ptr == saved) { slot = i; break; }
            }
        }
        if (hasArg && arg == 0) __atomic_add_fetch(&t.zeros, 1u, __ATOMIC_RELAXED);
        uint32_t match = 0;
        if (slot >= 0) {
            match = __atomic_add_fetch(&t.matches, 1u, __ATOMIC_RELAXED);
            if (hasArg && arg == 0) __atomic_add_fetch(&t.matchZeros, 1u, __ATOMIC_RELAXED);
        }
        if (call <= 12u || (match && match <= 24u)) {
            hk::diag::logLine("Phase2A HP path %s call=%u self=0x%zx slot=%d arg=%u hasArg=%u",
                name, call, static_cast<size_t>(ptr), slot, arg, static_cast<unsigned>(hasArg));
        }
    }

    void logPathTrace(const char* event, const char* name, PathTrace& t) {
        hk::diag::logLine("Phase2A HP path %s %s: calls=%u matched=%u zero=%u matchedZero=%u",
            event, name, __atomic_load_n(&t.calls, __ATOMIC_RELAXED),
            __atomic_load_n(&t.matches, __ATOMIC_RELAXED),
            __atomic_load_n(&t.zeros, __ATOMIC_RELAXED),
            __atomic_load_n(&t.matchZeros, __ATOMIC_RELAXED));
    }

    void logHpDiag(const char* event) {
        hk::diag::logLine("Phase2A HP diag %s: calls=%u nonzero=%u matched=%u unmatched=%u",
            event,
            __atomic_load_n(&hpDiagCalls, __ATOMIC_RELAXED),
            __atomic_load_n(&hpDiagNonzero, __ATOMIC_RELAXED),
            __atomic_load_n(&hpDiagMatched, __ATOMIC_RELAXED),
            __atomic_load_n(&hpDiagUnmatched, __ATOMIC_RELAXED));
        hk::diag::logLine("Phase2A HP setter diag %s: ready=%u calls=%u zero=%u",
            event, static_cast<unsigned>(__atomic_load_n(&hpSetterReady, __ATOMIC_ACQUIRE)),
            __atomic_load_n(&hpSetterCalls, __ATOMIC_RELAXED),
            __atomic_load_n(&hpSetterZero, __ATOMIC_RELAXED));
        logPathTrace(event, "setter", setterTrace);
        logPathTrace(event, "absolute", absoluteTrace);
        logPathTrace(event, "increase", increaseTrace);
        logPathTrace(event, "refresh", refreshTrace);
        hk::diag::logLine("Phase2A HP auto-refill %s: candidates=%u refilled=%u skipped=%u", event,
            __atomic_load_n(&hpGuardCandidates, __ATOMIC_RELAXED),
            __atomic_load_n(&hpGuardBlocked, __ATOMIC_RELAXED),
            __atomic_load_n(&hpGuardSkipped, __ATOMIC_RELAXED));
        hk::diag::logLine("Phase2A HP native read %s: fallback=%u failed=%u", event,
            __atomic_load_n(&hpGuardNativeReads, __ATOMIC_RELAXED),
            __atomic_load_n(&hpGuardReadFailures, __ATOMIC_RELAXED));
    }

    struct PartyCheckGuard {
        ~PartyCheckGuard() { __atomic_clear(&checkingParty, __ATOMIC_RELEASE); }
    };

    bool isCurrentPlayerPartyMember(const void* self) {
        if (!self || __atomic_test_and_set(&checkingParty, __ATOMIC_ACQUIRE))
            return false;
        PartyCheckGuard guard;
        auto party = cmn::GameData::GetPlayerParty();
        if (!party.m_ptr || !party.m_ptr->vtable || !party.m_ptr->vtable->GetMemberPtr)
            return false;
        for (int i = 0; i < 6; ++i) {
            auto member = party.m_ptr->GetMemberPtr(i);
            if (member.m_ptr && member.m_ptr->fields.m_pp &&
                static_cast<const void*>(member.m_ptr->fields.m_pp) == self)
                return true;
        }
        return false;
    }

    HkTrampoline<void, void*, uint32_t> PartyDamageHook = hk::hook::trampoline([](void* self, uint32_t damage) {
        if (__atomic_load_n(&hpProtection, __ATOMIC_ACQUIRE)) {
            const auto call = __atomic_add_fetch(&hpDiagCalls, 1u, __ATOMIC_RELAXED);
            if (damage != 0) {
                __atomic_add_fetch(&hpDiagNonzero, 1u, __ATOMIC_RELAXED);
                const bool matched = isCurrentPlayerPartyMember(self);
                if (matched) {
                    __atomic_add_fetch(&hpDiagMatched, 1u, __ATOMIC_RELAXED);
                } else {
                    __atomic_add_fetch(&hpDiagUnmatched, 1u, __ATOMIC_RELAXED);
                }
                if (call <= 8u) {
                    hk::diag::logLine("Phase2A HP diag hit %u: self=0x%zx damage=%u matched=%u",
                        call, reinterpret_cast<size_t>(self), damage, static_cast<unsigned>(matched));
                }
                // Diagnostic-only build: never change the incoming damage.
            } else if (call <= 8u) {
                hk::diag::logLine("Phase2A HP diag hit %u: zero damage", call);
            }
        }
        PartyDamageHook.orig(self, damage);
    });

    uint32_t autoRefillHp(void* self, uint32_t requested);

    // One shared write path, regardless of the source of damage.
    // The original native setter performs the only actual write.
    HkTrampoline<void, void*, uint32_t> HpSetterProbe = hk::hook::trampoline([](void* self, uint32_t hp) {
        if (__atomic_load_n(&hpProtection, __ATOMIC_ACQUIRE)) {
            const auto call = __atomic_add_fetch(&hpSetterCalls, 1u, __ATOMIC_RELAXED);
            if (hp == 0)
                __atomic_add_fetch(&hpSetterZero, 1u, __ATOMIC_RELAXED);
            if (call <= 32u)
                hk::diag::logLine("Phase2A HP setter hit %u: accessor=0x%zx hp=%u",
                    call, reinterpret_cast<size_t>(self), hp);
        }
        tracePath(setterTrace, "setter", self, hp, true, true);
        HpSetterProbe.orig(self, autoRefillHp(self, hp));
    });

    // A private snapshot of an already-decoded fast-mode accessor is used
    // only to validate identity and bounds, never to write anything. The
    // native HP getter (which owns its accessor lock) obtains current HP.
    // The checksum may intentionally be stale in a native fast-mode session.
    bool readFastModeHp(pml::pokepara::Accessor* acc, uint32_t& current, uint32_t& maxHp) {
        using namespace za_party_stats;
        if (!acc || !nativeHpGetter || !acc->coreData || !acc->calcData ||
            read_flag(&acc->isEncoded) || !read_flag(&acc->isFastMode)) return false;
        auto* core = acc->coreData;
        auto* calc = acc->calcData;
        CoreData a{}, b{};
        CalcData c{}, d{};
        copy_live(&a, core, sizeof(a));
        copy_live(&c, calc, sizeof(c));
        copy_live(&b, core, sizeof(b));
        copy_live(&d, calc, sizeof(d));
        if (acc->coreData != core || acc->calcData != calc ||
            read_flag(&acc->isEncoded) || !read_flag(&acc->isFastMode) ||
            std::memcmp(&a, &b, sizeof(a)) || std::memcmp(&c, &d, sizeof(c)) ||
            a.badEgg || a.GetCoreDataBlockB().egg ||
            a.GetCoreDataBlockA().monsno < 1 || a.GetCoreDataBlockA().monsno > 1025 ||
            c.level < 1 || c.level > 100 || !c.maxHp || c.hpOffset != 0 ||
            a.GetCoreDataBlockB().hp > c.maxHp) return false;
        const auto hp = nativeHpGetter(acc);
        // If the identity/state changed while the getter held its lock,
        // defer to the native game path. Do not repair or force a write.
        CoreData after{};
        CalcData afterCalc{};
        if (acc->coreData != core || acc->calcData != calc ||
            read_flag(&acc->isEncoded) || !read_flag(&acc->isFastMode)) return false;
        copy_live(&after, core, sizeof(after));
        copy_live(&afterCalc, calc, sizeof(afterCalc));
        if (acc->coreData != core || acc->calcData != calc ||
            read_flag(&acc->isEncoded) || !read_flag(&acc->isFastMode) ||
            std::memcmp(&a, &after, sizeof(a)) || std::memcmp(&c, &afterCalc, sizeof(c)) ||
            hp != after.GetCoreDataBlockB().hp || hp > c.maxHp) return false;
        current = hp;
        maxHp = c.maxHp;
        return true;
    }

    // Refill at the common Accessor setter, rather than intercepting individual
    // damage paths. Restrict to sampled AND currently owned accessors.
    // Do not force a write if identity, bounds, or data state is uncertain.
    uint32_t autoRefillHp(void* self, uint32_t requested) {
        if (!self || requested > 0xffffu ||
            !__atomic_load_n(&hpProtection, __ATOMIC_ACQUIRE)) return requested;
        const auto ptr = reinterpret_cast<uintptr_t>(self);
        bool sampled = false;
        for (int i = 0; i < 6; ++i) {
            if (ptr == __atomic_load_n(&tracedPartyAccessor[i], __ATOMIC_RELAXED)) {
                sampled = true;
                break;
            }
        }
        if (!sampled || __atomic_test_and_set(&checkingParty, __ATOMIC_ACQUIRE)) return requested;
        PartyCheckGuard guard;
        const auto candidate = __atomic_add_fetch(&hpGuardCandidates, 1u, __ATOMIC_RELAXED);
        auto party = cmn::GameData::GetPlayerParty();
        if (party.m_ptr && party.m_ptr->vtable && party.m_ptr->vtable->GetMemberPtr) {
            for (int i = 0; i < 6; ++i) {
                auto member = party.m_ptr->GetMemberPtr(i);
                if (!member.m_ptr || !member.m_ptr->fields.m_pp) continue;
                auto* pp = member.m_ptr->fields.m_pp;
                if (reinterpret_cast<uintptr_t>(pp) !=
                    __atomic_load_n(&tracedPartyParam[i], __ATOMIC_RELAXED)) continue;
                auto* core = pp->castTo<pml::pokepara::CoreParam>();
                if (!core || !core->fields.m_accessor ||
                    static_cast<const void*>(core->fields.m_accessor) != self ||
                    reinterpret_cast<uintptr_t>(self) !=
                    __atomic_load_n(&tracedPartyAccessor[i], __ATOMIC_RELAXED)) continue;
                auto* acc = core->fields.m_accessor;
                za_party_stats::Snapshot snap{};
                uint32_t current = 0, maxHp = 0;
                if (za_party_stats::snapshot(acc, snap)) {
                    const auto& a = snap.decoded.GetCoreDataBlockA();
                    const auto& b = snap.decoded.GetCoreDataBlockB();
                    current = b.hp;
                    maxHp = snap.calc.maxHp;
                    if (b.egg || a.monsno < 1 || a.monsno > 1025 ||
                        !maxHp || current > maxHp || snap.calc.hpOffset != 0 ||
                        snap.calc.level < 1 || snap.calc.level > 100) break;
                } else if (reinterpret_cast<uintptr_t>(acc) ==
                        __atomic_load_n(&tracedPartyAccessor[i], __ATOMIC_RELAXED) &&
                        readFastModeHp(acc, current, maxHp)) {
                    const auto n = __atomic_add_fetch(&hpGuardNativeReads, 1u, __ATOMIC_RELAXED);
                    if (n <= 16u) hk::diag::logLine("Phase2A HP native fallback slot=%d hp=%u max=%u requested=%u",
                        i, current, maxHp, requested);
                } else {
                    const auto n = __atomic_add_fetch(&hpGuardReadFailures, 1u, __ATOMIC_RELAXED);
                    if (n <= 24u) hk::diag::logLine("Phase2A HP native fallback unavailable slot=%d encoded=%u fast=%u requested=%u",
                        i, static_cast<unsigned>(za_party_stats::read_flag(&acc->isEncoded)),
                        static_cast<unsigned>(za_party_stats::read_flag(&acc->isFastMode)), requested);
                    break;
                }
                // Keep normal writes for already-fainted Pokemon and unusual
                // HP limits. For an active Pokemon, refill any sub-max request
                // including a lethal hit, without issuing a second write.
                const bool refill = current > 0 && requested < maxHp &&
                    __atomic_load_n(&hpProtection, __ATOMIC_ACQUIRE);
                if (refill) {
                    const auto n = __atomic_add_fetch(&hpGuardBlocked, 1u, __ATOMIC_RELAXED);
                    if (n <= 32u)
                        hk::diag::logLine("Phase2A HP refill slot=%d old=%u requested=%u target=%u",
                            i, current, requested, maxHp);
                    return maxHp;
                }
                if (candidate <= 24u)
                    hk::diag::logLine("Phase2A HP guard pass slot=%d old=%u requested=%u max=%u",
                        i, current, requested, maxHp);
                return requested;
            }
        }
        const auto skipped = __atomic_add_fetch(&hpGuardSkipped, 1u, __ATOMIC_RELAXED);
        if (skipped <= 8u)
            hk::diag::logLine("Phase2A HP guard skipped: ownership or snapshot unavailable");
        return requested;
    }

    // Upper paths are trace-only; all refill decisions occur once at Setter.
    HkTrampoline<void, void*, uint32_t> HpAbsoluteProbe = hk::hook::trampoline([](void* self, uint32_t hp) {
        tracePath(absoluteTrace, "absolute", self, hp, false, true);
        HpAbsoluteProbe.orig(self, hp);
    });
    HkTrampoline<void, void*, uint32_t> HpIncreaseProbe = hk::hook::trampoline([](void* self, uint32_t amount) {
        tracePath(increaseTrace, "increase", self, amount, false, true);
        HpIncreaseProbe.orig(self, amount);
    });
    HkTrampoline<void, void*> HpRefreshProbe = hk::hook::trampoline([](void* self) {
        tracePath(refreshTrace, "refresh", self, 0u, false, false);
        HpRefreshProbe.orig(self);
    });

    void installPartyDamageHook() {
        // RECOMP may omit rtld from the auto-load list. Select by Build ID,
        // not the fixed module index used on the console.
        const hk::ro::RoModule* module = nullptr;
        for (size_t i = 0; i < hk::ro::getNumModules(); ++i) {
            const auto* candidate = hk::ro::getModuleByIndex(static_cast<int>(i));
            if (!candidate || !candidate->getBuildId() ||
                std::memcmp(candidate->getBuildId(), kBuildId, sizeof(kBuildId)) != 0)
                continue;
            if (module) {
                hk::diag::logLine("Phase2A HP: duplicate matching Build ID; skipped");
                __atomic_store_n(&hpHookStatus, "ambiguous build", __ATOMIC_RELEASE);
                return;
            }
            module = candidate;
            hk::diag::logLine("Phase2A HP: matched module %zu, text base 0x%zx, size 0x%zx",
                i, static_cast<size_t>(module->text().start()), static_cast<size_t>(module->text().size()));
        }
        if (!module) {
            hk::diag::logLine("Phase2A HP: no matching game Build ID");
            __atomic_store_n(&hpHookStatus, "unsupported build", __ATOMIC_RELEASE);
            return;
        }
        if (module->text().size() < kOriginalHpWrite + sizeof(uint32_t)) {
            hk::diag::logLine("Phase2A HP: text section too small");
            __atomic_store_n(&hpHookStatus, "text range mismatch", __ATOMIC_RELEASE);
            return;
        }
        const auto base = module->text().start();
        const auto readWord = [base](uintptr_t offset) {
            return *reinterpret_cast<const uint32_t*>(base + offset);
        };
        const struct { uintptr_t offset; uint32_t word; } checks[] = {
            {kDamageEntry, 0xA9BD7BFD},
            {kDamageEntry + 4, 0xF9000BF5},
            {kDamageEntry + 8, 0xA9024FF4},
            {kDamageEntry + 12, 0x910003FD},
            {kDamageSubtract, 0x6B140108},
            {kDamageTail, 0x14003F58},
            {kOriginalHpWrite, 0x91002108},
            {kHpGetterEntry, 0xA9BC7BFD},
            {kHpGetterEntry + 0x18, 0xAA0003F4},
            {0x00E4896C, 0x79406535},
            {0x00E48994, 0x79406535},
            {0x00E48A20, 0x2A1503E0},
            {kHpSetterEntry, 0xA9BC7BFD},
            {kHpSetterEntry + 4, 0xA9015FF8},
            {kHpSetterEntry + 8, 0xA90257F6},
            {kHpSetterEntry + 12, 0xA9034FF4},
            {kHpSetterEntry + 24, 0x2A0103F5},
            {kOriginalHpWrite + 4, 0x79006515},
            {kHpAbsoluteEntry, 0xA9BD7BFD},
            {kHpAbsoluteEntry + 16, 0x2A0103F4},
            {0x007334F0, 0x141C7A74},
            {kHpIncreaseEntry, 0xA9BD7BFD},
            {kHpIncreaseEntry + 16, 0x2A0103F4},
            {0x00A6D640, 0x140F9220},
            {kHpRefreshEntry, 0xA9BE7BFD},
            {kHpRefreshEntry + 12, 0xAA0003F3},
            {0x0061950C, 0x1420E26D},
            {0x00619528, 0x1420E266},
        };
        for (const auto& check : checks) {
            const auto actual = readWord(check.offset);
            if (actual != check.word) {
                hk::diag::logLine("Phase2A HP: instruction mismatch +0x%zx expected %08x got %08x",
                    static_cast<size_t>(check.offset), check.word, actual);
                __atomic_store_n(&hpHookStatus, "instruction mismatch", __ATOMIC_RELEASE);
                return;
            }
        }
        nativeHpGetter = reinterpret_cast<NativeHpGetter>(base + kHpGetterEntry);
        const auto result = PartyDamageHook.installAtOffset(module, kDamageEntry);
        hk::diag::logLine("Phase2A HP: hook installation %s (result 0x%x)",
            result.succeeded() ? "ready" : "failed", result.getValue());
        __atomic_store_n(&hpHookStatus, result.succeeded() ? "ready" : "hook install failed", __ATOMIC_RELEASE);
        const auto setterResult = HpSetterProbe.installAtOffset(module, kHpSetterEntry);
        hk::diag::logLine("Phase2A HP setter probe: %s (result 0x%x)",
            setterResult.succeeded() ? "ready" : "failed", setterResult.getValue());
        __atomic_store_n(&hpSetterReady, setterResult.succeeded(), __ATOMIC_RELEASE);
        const auto absResult = HpAbsoluteProbe.installAtOffset(module, kHpAbsoluteEntry);
        const auto incResult = HpIncreaseProbe.installAtOffset(module, kHpIncreaseEntry);
        const auto refreshResult = HpRefreshProbe.installAtOffset(module, kHpRefreshEntry);
        hk::diag::logLine("Phase2A HP path install absolute=0x%x increase=0x%x refresh=0x%x",
            absResult.getValue(), incResult.getValue(), refreshResult.getValue());
        const bool ready = result.succeeded() && setterResult.succeeded() &&
            absResult.succeeded() && incResult.succeeded() && refreshResult.succeeded();
        __atomic_store_n(&hpHookReady, ready, __ATOMIC_RELEASE);
        __atomic_store_n(&hpHookStatus, ready ? "ready (shared setter auto-refill TEST)" : "diagnostic hook install failed", __ATOMIC_RELEASE);
    }
}

bool phase2PartyHpAvailable() {
    return __atomic_load_n(&hpHookReady, __ATOMIC_ACQUIRE);
}

const char* phase2PartyHpStatus() {
    return __atomic_load_n(&hpHookStatus, __ATOMIC_ACQUIRE);
}

void setPhase2PartyHp(bool enabled) {
    const bool active = enabled && phase2PartyHpAvailable();
    if (active) {
        __atomic_store_n(&hpDiagCalls, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpDiagNonzero, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpDiagMatched, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpDiagUnmatched, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpSetterCalls, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpSetterZero, 0u, __ATOMIC_RELAXED);
        resetPathTrace(setterTrace);
        resetPathTrace(absoluteTrace);
        resetPathTrace(increaseTrace);
        resetPathTrace(refreshTrace);
        __atomic_store_n(&hpGuardCandidates, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpGuardBlocked, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpGuardSkipped, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpGuardNativeReads, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&hpGuardReadFailures, 0u, __ATOMIC_RELAXED);
        samplePartyForTrace();
    }
    __atomic_store_n(&hpProtection, active, __ATOMIC_RELEASE);
    Logger::log("Phase2A party HP protection: %s\n", active ? "on" : "off");
    logHpDiag(active ? "start" : "stop");
}

void battle_hooks() {
    CaptureHook.installAtPtr(pun<void*>(&pml::Capture::Judge));
    ExpCalcHook.installAtPtr(&pml::battle::Exp::CalcExp);
    ChangeEncounterHook.installAtPtr(pun<void*>(&pml::pokepara::InitialSpec::FixInitSpec));
    MegaEnergySetHook.installAtPtr(pun<void*>(&ik::TrainerComponent::SetMegaEnergy));
    installPartyDamageHook();
}
