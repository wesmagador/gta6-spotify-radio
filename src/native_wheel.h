#pragma once

#include <windows.h>

#include <cstdint>
#include <cstring>

#include "mp3_station.h"
#include "safe_mem.h"

namespace vice_radio {

inline constexpr uint32_t kViceClassicsHash = 0x56434C53u;  // 'VCLS'
inline constexpr uint32_t kViceTopsHash     = 0x56544F50u;  // 'VTOP'
inline constexpr uint32_t kDonorClassics    = 0xFD094486u;  // radio_mudclub (256x256 S4K)
inline constexpr uint32_t kDonorTops        = 0x914C61B6u;  // 2nd off-wheel donor (128x128 S4K)

inline constexpr uint32_t kViceClassicsDefaultLabel = 0xE79A1201u;
inline constexpr uint32_t kViceTopsDefaultLabel     = 0xE79A1202u;

inline uint32_t getViceClassicsLabelHash() {
    static const uint32_t h = joaat("VICE_CLASSICS_STATION_NAME");
    return h;
}

inline uint32_t getViceTopsLabelHash() {
    static const uint32_t h = joaat("VICE_TOPS_STATION_NAME");
    return h;
}

namespace wheel_const {
inline constexpr uintptr_t kRadioPtrRva = 0x0AB5CDF8;
inline constexpr uint32_t O_TAB         = 0x008;
inline constexpr uint32_t O_TAB_CNT     = 0x010;
inline constexpr uint32_t O_LIST        = 0x040;
inline constexpr uint32_t O_COUNT       = 0x840;
inline constexpr uint32_t O_WHEEL       = 0x964;
inline constexpr uint32_t O_CHANGE      = 0x978;
inline constexpr uint32_t O_CUR         = 0xF60;
inline constexpr uint32_t ST_SIZE       = 0x668;
inline constexpr uint32_t ST_ASSET      = 0x360;
inline constexpr uint32_t ST_GENRE      = 0x380;
inline constexpr uint32_t AS_OFF        = 0x700;
inline constexpr uint32_t AS_MAX        = 0x400;
}  // namespace wheel_const

// Pure helper (testable standalone without GTA process):
// Clones a template station struct + RadioStationSettings asset into a 0x1000-byte page,
// rebases all self-pointers, clears runtime track lists / genre so the game outputs silence,
// and assigns `stationHash` as the cloned station's 32-bit hash.
inline int buildStationCloneInBuffer(const uint8_t* tplBytes,
                                     uintptr_t tplAddr,
                                     const uint8_t* assetBytes,
                                     uint32_t assetMaxLen,
                                     uint8_t* outBuf4096,
                                     uintptr_t outAddr,
                                     uint32_t stationHash,
                                     uint32_t* outAssetLen = nullptr) {
    using namespace wheel_const;
    if (!tplBytes || !assetBytes || !outBuf4096 || assetMaxLen < 0x10) return -1;

    std::memset(outBuf4096, 0, 0x1000);
    std::memcpy(outBuf4096, tplBytes, ST_SIZE);

    int rebased = 0;
    for (uint32_t k = 0; k + 8 <= ST_SIZE; k += 8) {
        uint64_t v = 0;
        std::memcpy(&v, outBuf4096 + k, 8);
        if (v >= tplAddr && v < tplAddr + ST_SIZE) {
            v = static_cast<uint64_t>(outAddr) + (v - static_cast<uint64_t>(tplAddr));
            std::memcpy(outBuf4096 + k, &v, 8);
            ++rebased;
        }
    }

    auto put32 = [&](uint32_t off, uint32_t val) { std::memcpy(outBuf4096 + off, &val, 4); };
    auto put64 = [&](uint32_t off, uint64_t val) { std::memcpy(outBuf4096 + off, &val, 8); };

    put32(0x14, 0);
    std::memset(outBuf4096 + 0x20, 0, 0x100);
    put32(0x120, 10);
    put64(0x124, 0);
    put32(0x12C, 0);
    put64(0x330, 0xFFFFFFFFull);
    put32(0x338, 0);
    put64(0x340, 0x7Full);
    put64(0x348, 0x7Full);
    std::memset(outBuf4096 + 0x350, 0, 0x10);
    // Clear playback state + genre at +0x380 so NPCs/world radios never tune to custom clones
    std::memset(outBuf4096 + 0x368, 0, 0x38);
    put64(0x3A0, 0xBFF0000000000000ull);  // -1.0
    std::memset(outBuf4096 + 0x3E7, 0, 0x60A - 0x3E7);
    put32(0x61C, 0xFFFFFFFFu);

    // Clear copied runtime track lists (pointer + count pairs) -> silence from game engine
    put64(0x3C0, 0);
    put64(0x3D8, 0);

    // Clone and strip asset track lists
    uint32_t alen = (assetMaxLen < AS_MAX) ? assetMaxLen : AS_MAX;
    uint8_t as[AS_MAX]{};
    std::memcpy(as, assetBytes, alen);
    for (uint32_t k = 12; k + 5 <= alen; ++k) {
        if (as[k] == 0x10 && as[k + 2] == 0xA0 && as[k + 3] == 0xAA && as[k + 4] == 0xAA) {
            alen = k;
            break;
        }
    }
    std::memcpy(as + 8, &stationHash, 4);
    if (alen > 0x48) {
        std::memset(as + 0x3C, 0, 4);
        std::memset(as + 0x40, 0, alen - 0x40);
    }
    if (alen >= 0x3C) {
        std::memset(as + 0x38, 0, 4);
    }

    std::memcpy(outBuf4096 + AS_OFF, as, alen);
    const uint64_t clonedAssetAddr = static_cast<uint64_t>(outAddr + AS_OFF);
    std::memcpy(outBuf4096 + ST_ASSET, &clonedAssetAddr, 8);
    if (outAssetLen) *outAssetLen = alen;
    return rebased;
}

class NativeWheelInjector {
public:
    NativeWheelInjector() = default;
    ~NativeWheelInjector() { shutdown(); }

    NativeWheelInjector(const NativeWheelInjector&) = delete;
    NativeWheelInjector& operator=(const NativeWheelInjector&) = delete;

    void shutdown() {
        for (int i = 0; i < 2; ++i) {
            if (clone_[i]) {
                VirtualFree(clone_[i], 0, MEM_RELEASE);
                clone_[i] = nullptr;
            }
        }
        if (uiTab_) {
            VirtualFree(uiTab_, 0, MEM_RELEASE);
            uiTab_ = nullptr;
        }
        built_ = false;
        injected_ = false;
        objValidated_ = false;
        obj_ = 0;
    }

    bool isInjected() const {
        return injected_;
    }

    bool verifyOnWheel() {
        injected_ = bothOnWheel();
        return injected_;
    }

    uint64_t currentStationPtr() const {
        if (!objValidated_ || !built_) return 0;
        return *reinterpret_cast<const volatile uint64_t*>(obj_ + wheel_const::O_CUR);
    }

    // Fast path: 0 VirtualQuery calls per frame once objValidated_ is verified
    int activeStation() const {
        const uint64_t cur = currentStationPtr();
        if (cur == 0) return 0;
        if (clone_[0] && cur == reinterpret_cast<uint64_t>(clone_[0])) return 1;
        if (clone_[1] && cur == reinterpret_cast<uint64_t>(clone_[1])) return 2;
        return 0;
    }

    uint64_t activeStationHash() const {
        int st = activeStation();
        if (st == 1) return kViceClassicsHash;
        if (st == 2) return kViceTopsHash;
        return 0;
    }

    void updateLabels(LogFn log, uint32_t classicsLabel, uint32_t topsLabel) {
        if (!obj_ || !built_) return;
        const uintptr_t tab = static_cast<uintptr_t>(safeReadU64(obj_ + wheel_const::O_TAB));
        uint16_t cnt = safeReadU16(obj_ + wheel_const::O_TAB_CNT);
        if (!tab || !cnt || cnt > 220) return;

        uint8_t tabBuf[220 * 0x18]{};
        if (!safeRead(tab, tabBuf, static_cast<size_t>(cnt) * 0x18u)) return;

        bool changed = false;
        for (uint16_t i = 0; i < cnt; ++i) {
            const uint8_t* rec = tabBuf + static_cast<size_t>(i) * 0x18u;
            uint32_t h = 0, curLbl = 0;
            std::memcpy(&h, rec, 4);
            std::memcpy(&curLbl, rec + 4, 4);
            const uintptr_t recAddr = tab + static_cast<uintptr_t>(i) * 0x18u;
            if (h == kViceClassicsHash && curLbl != classicsLabel) {
                safeWrite(recAddr + 4, &classicsLabel, 4);
                changed = true;
            } else if (h == kViceTopsHash && curLbl != topsLabel) {
                safeWrite(recAddr + 4, &topsLabel, 4);
                changed = true;
            }
        }
        if (changed && log) {
            logFmt(log, "ViceRadio wheel: labels UI atualizados (%08X / %08X)", classicsLabel, topsLabel);
        }
    }

    bool inject(LogFn log, void* (*vhGetGameBase)(), uint32_t classicsLabel, uint32_t topsLabel) {
        using namespace wheel_const;
        if (!findObject(log, vhGetGameBase)) return false;
        if (verifyOnWheel()) {
            updateLabels(log, classicsLabel, topsLabel);
            return true;
        }

        const uint32_t count = safeReadU32(obj_ + O_COUNT);
        const uint32_t wheel = safeReadU32(obj_ + O_WHEEL);
        if (count < 100 || count > 248 || wheel < 10 || wheel > 40) {
            if (!warnedRange_) {
                warnedRange_ = true;
                logFmt(log, "ViceRadio wheel: count=%u wheel=%u fora do esperado, aguardando...", count, wheel);
            }
            return false;
        }

        uint64_t list[256]{};
        if (!safeRead(obj_ + O_LIST, list, 8ULL * (count + 1))) {
            return false;
        }

        if (!built_) {
            const uintptr_t cur = static_cast<uintptr_t>(safeReadU64(obj_ + O_CUR));
            uintptr_t tpl = 0;
            for (uint32_t i = 1; i < wheel && !tpl; ++i) {
                const uintptr_t s = static_cast<uintptr_t>(list[i]);
                if (!s || s == cur) continue;
                if (safeReadU64(s) == s &&
                    safeReadU64(s + 0x18) == s + 0x20 &&
                    safeReadU64(s + 0x190) == s + 0x198 &&
                    safeReadU64(s + 0x268) == s + 0x270) {
                    tpl = s;
                }
            }
            if (!tpl) {
                if (!warnedTpl_) {
                    warnedTpl_ = true;
                    logFmt(log, "ViceRadio wheel: nenhuma estacao template ociosa encontrada ainda");
                }
                return false;
            }

            uint8_t tplBytes[ST_SIZE]{};
            if (!safeRead(tpl, tplBytes, ST_SIZE)) return false;
            const uintptr_t assetAddr = static_cast<uintptr_t>(safeReadU64(tpl + ST_ASSET));
            uint8_t assetBytes[AS_MAX]{};
            if (!assetAddr || !safeRead(assetAddr, assetBytes, AS_MAX)) return false;

            const uint32_t hashes[2] = {kViceClassicsHash, kViceTopsHash};
            for (int i = 0; i < 2; ++i) {
                if (!clone_[i]) {
                    clone_[i] = static_cast<uint8_t*>(
                        VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                }
                if (!clone_[i]) {
                    logFmt(log, "ViceRadio wheel: falha no VirtualAlloc para estacao %d", i);
                    return false;
                }
                uint32_t alen = 0;
                int rebased = buildStationCloneInBuffer(
                    tplBytes, tpl, assetBytes, AS_MAX,
                    clone_[i], reinterpret_cast<uintptr_t>(clone_[i]), hashes[i], &alen);
                if (rebased < 0) return false;
                logFmt(log, "ViceRadio wheel: clone[%d] (%08X) criado de tpl=%llx (rebased=%d, asset=%uB)",
                       i, hashes[i], static_cast<unsigned long long>(tpl), rebased, alen);
            }
            built_ = true;
        }

        // Prevent duplicate off-wheel entries if game kept partial pointers
        for (uint32_t i = 0; i < count; ++i) {
            if (list[i] == reinterpret_cast<uint64_t>(clone_[0]) ||
                list[i] == reinterpret_cast<uint64_t>(clone_[1])) {
                return false;
            }
        }

        if (count + 2 > 252) return false;

        // Shift off-wheel stations up by 2 slots, insert Classics at list[wheel] and Tops at list[wheel + 1]
        const uint32_t offWheelCount = count - wheel;
        bool ok = true;
        if (offWheelCount > 0) {
            ok = ok && safeWrite(obj_ + O_LIST + 8ULL * (wheel + 2), &list[wheel], 8ULL * offWheelCount);
        }
        const uint64_t p0 = reinterpret_cast<uint64_t>(clone_[0]);
        const uint64_t p1 = reinterpret_cast<uint64_t>(clone_[1]);
        const uint32_t newCount = count + 2;
        const uint32_t newWheel = wheel + 2;
        const uint8_t changedFlag = 1;

        ok = ok && safeWrite(obj_ + O_LIST + 8ULL * wheel, &p0, 8);
        ok = ok && safeWrite(obj_ + O_LIST + 8ULL * (wheel + 1), &p1, 8);
        ok = ok && safeWrite(obj_ + O_COUNT, &newCount, 4);
        ok = ok && safeWrite(obj_ + O_WHEEL, &newWheel, 4);
        ok = ok && safeWrite(obj_ + O_CHANGE, &changedFlag, 1);

        if (!ok) {
            logFmt(log, "ViceRadio wheel: falha ao gravar estacoes na lista do carrossel");
            return false;
        }

        logFmt(log, "ViceRadio wheel: 2 radios adicionadas nos slots %u e %u (wheel=%u, total=%u)",
               wheel, wheel + 1, newWheel, newCount);

        injected_ = true;
        upsertUiEntries(log, classicsLabel, topsLabel);
        return true;
    }

private:
    uintptr_t obj_ = 0;
    uint8_t* clone_[2]{nullptr, nullptr};
    uint8_t* uiTab_ = nullptr;
    bool built_ = false;
    bool injected_ = false;
    bool objValidated_ = false;
    bool warnedBase_ = false;
    bool warnedObj_ = false;
    bool warnedRange_ = false;
    bool warnedTpl_ = false;

    bool findObject(LogFn log, void* (*vhGetGameBase)()) {
        uint8_t* base = findGameBase(vhGetGameBase);
        if (!base) {
            if (!warnedBase_) {
                warnedBase_ = true;
                logFmt(log, "ViceRadio wheel: aguardando base do jogo...");
            }
            return false;
        }
        const uintptr_t nextObj = static_cast<uintptr_t>(
            safeReadU64(reinterpret_cast<uintptr_t>(base) + wheel_const::kRadioPtrRva));
        if (!nextObj) {
            obj_ = 0;
            objValidated_ = false;
            if (!warnedObj_) {
                warnedObj_ = true;
                logFmt(log, "ViceRadio wheel: aguardando objeto de radio (%llx)...",
                       static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(base) + wheel_const::kRadioPtrRva));
            }
            return false;
        }
        if (nextObj != obj_ || !objValidated_) {
            obj_ = nextObj;
            objValidated_ = isRangeAccessible(obj_, 0x1000, false, false);
        }
        return objValidated_;
    }

    bool bothOnWheel() const {
        if (!objValidated_ || !built_ || !clone_[0] || !clone_[1]) return false;
        const uint32_t wheel = *reinterpret_cast<const volatile uint32_t*>(obj_ + wheel_const::O_WHEEL);
        if (wheel == 0 || wheel > 64) return false;
        uint64_t list[64]{};
        if (!safeRead(obj_ + wheel_const::O_LIST, list, 8ULL * wheel)) return false;
        bool found0 = false, found1 = false;
        const uint64_t p0 = reinterpret_cast<uint64_t>(clone_[0]);
        const uint64_t p1 = reinterpret_cast<uint64_t>(clone_[1]);
        for (uint32_t i = 0; i < wheel; ++i) {
            if (list[i] == p0) found0 = true;
            if (list[i] == p1) found1 = true;
        }
        return found0 && found1;
    }

    void upsertUiEntries(LogFn log, uint32_t classicsLabel, uint32_t topsLabel) {
        using namespace wheel_const;
        const uintptr_t tab = static_cast<uintptr_t>(safeReadU64(obj_ + O_TAB));
        uint16_t cnt = safeReadU16(obj_ + O_TAB_CNT);
        uint16_t cap = safeReadU16(obj_ + O_TAB_CNT + 2);
        if (!tab || !cnt || cnt > 200) {
            logFmt(log, "ViceRadio wheel: UI table inesperada (tab=%llx cnt=%u)",
                   static_cast<unsigned long long>(tab), cnt);
            return;
        }

        uint8_t tabBuf[200 * 0x18]{};
        if (!safeRead(tab, tabBuf, static_cast<size_t>(cnt) * 0x18u)) return;

        auto findLogo = [&](uint32_t stationHash) -> uint64_t {
            for (uint16_t i = 0; i < cnt; ++i) {
                const uint8_t* rec = tabBuf + static_cast<size_t>(i) * 0x18u;
                uint32_t h = 0;
                std::memcpy(&h, rec, 4);
                if (h == stationHash) {
                    uint64_t ptr = 0;
                    std::memcpy(&ptr, rec + 8, 8);
                    return ptr;
                }
            }
            return 0;
        };

        uint64_t logo0 = findLogo(kDonorClassics);
        uint64_t logo1 = findLogo(kDonorTops);
        if (!logo0) logo0 = logo1;
        if (!logo1) logo1 = logo0;
        logFmt(log, "ViceRadio wheel: UI donors logo0(%08X)=%llx logo1(%08X)=%llx",
               kDonorClassics, static_cast<unsigned long long>(logo0),
               kDonorTops, static_cast<unsigned long long>(logo1));

        struct Wanted {
            uint32_t hash;
            uint32_t label;
            uint64_t logo;
        } entries[2] = {
            {kViceClassicsHash, classicsLabel, logo0},
            {kViceTopsHash, topsLabel, logo1},
        };

        uint8_t pendingRec[2][0x18]{};
        int pendingCount = 0;

        for (int s = 0; s < 2; ++s) {
            bool updated = false;
            for (uint16_t i = 0; i < cnt; ++i) {
                const uint8_t* rec = tabBuf + static_cast<size_t>(i) * 0x18u;
                uint32_t h = 0;
                std::memcpy(&h, rec, 4);
                if (h == entries[s].hash) {
                    const uintptr_t e = tab + static_cast<uintptr_t>(i) * 0x18u;
                    safeWrite(e + 4, &entries[s].label, 4);
                    if (entries[s].logo) safeWrite(e + 8, &entries[s].logo, 8);
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                std::memcpy(pendingRec[pendingCount] + 0, &entries[s].hash, 4);
                std::memcpy(pendingRec[pendingCount] + 4, &entries[s].label, 4);
                std::memcpy(pendingRec[pendingCount] + 8, &entries[s].logo, 8);
                ++pendingCount;
            }
        }

        if (pendingCount == 0) return;

        if (cap >= static_cast<uint16_t>(cnt + pendingCount) && cap < 1024) {
            bool ok = true;
            for (int k = 0; k < pendingCount; ++k) {
                ok = ok && safeWrite(tab + static_cast<uintptr_t>(cnt + k) * 0x18u, pendingRec[k], 0x18);
            }
            const uint16_t newCnt = static_cast<uint16_t>(cnt + pendingCount);
            ok = ok && safeWrite(obj_ + O_TAB_CNT, &newCnt, 2);
            logFmt(log, "ViceRadio wheel: %d UI records appended in place (%s)", pendingCount, ok ? "ok" : "FAIL");
            return;
        }

        if (!uiTab_) {
            uiTab_ = static_cast<uint8_t*>(
                VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        }
        if (!uiTab_ || (static_cast<size_t>(cnt) + pendingCount) * 0x18u > 0x4000) {
            logFmt(log, "ViceRadio wheel: falha ao alocar uiTab_");
            return;
        }
        if (!safeRead(tab, uiTab_, static_cast<size_t>(cnt) * 0x18u)) return;
        for (int k = 0; k < pendingCount; ++k) {
            std::memcpy(uiTab_ + static_cast<size_t>(cnt + k) * 0x18u, pendingRec[k], 0x18);
        }

        const uint64_t newTabPtr = reinterpret_cast<uint64_t>(uiTab_);
        const uint16_t newCnt = static_cast<uint16_t>(cnt + pendingCount);
        bool ok = safeWrite(obj_ + O_TAB, &newTabPtr, 8) && safeWrite(obj_ + O_TAB_CNT, &newCnt, 2);
        if (ok && cap >= cnt && cap < 1024) {
            ok = ok && safeWrite(obj_ + O_TAB_CNT + 2, &newCnt, 2);
        }
        logFmt(log, "ViceRadio wheel: UI table movida para %p com +%d registros (%s)",
               uiTab_, pendingCount, ok ? "ok" : "FAIL");
    }
};

// Tracks which custom radio station stays active in a vehicle across climb-out/re-entry animations,
// while still turning off immediately when the user selects a native station or turns radio OFF.
struct VehicleRadioTracker {
    uint64_t vehA = 0;
    uint64_t vehB = 0;
    int savedStation = 0;
    uint64_t lastCustomInVehMs = 0;
    bool prevInVeh = false;
    uint64_t enteredVehMs = 0;

    int update(bool inVeh,
               bool vehAlive,
               uint64_t curVehA,
               uint64_t curVehB,
               int nativeCustom,
               uint64_t curStationPtr,
               bool playOutsideCar,
               uint64_t nowMs,
               uint64_t wheelOpenMs) {
        if (inVeh) {
            if (!prevInVeh) enteredVehMs = nowMs;
            prevInVeh = true;

            const bool curValid = (curVehA | curVehB) != 0;
            const bool sameVeh = curValid && (curVehA == vehA && curVehB == vehB);

            if (nativeCustom == 1 || nativeCustom == 2) {
                if (curValid) {
                    vehA = curVehA;
                    vehB = curVehB;
                }
                savedStation = nativeCustom;
                lastCustomInVehMs = nowMs;
                return nativeCustom;
            }
            if (curStationPtr != 0) {
                savedStation = 0;
                return 0;
            }

            const bool wheelRecentlyOpen =
                (wheelOpenMs != 0 && nowMs >= wheelOpenMs && (nowMs - wheelOpenMs) < 1800ULL);
            if (!sameVeh || wheelRecentlyOpen) {
                savedStation = 0;
                return 0;
            }
            if (savedStation != 0 &&
                ((nowMs - lastCustomInVehMs) < 2500ULL || (nowMs - enteredVehMs) < 2500ULL)) {
                return savedStation;
            }
            savedStation = 0;
            return 0;
        }

        prevInVeh = false;
        if (!vehAlive) {
            vehA = 0;
            vehB = 0;
            savedStation = 0;
            return 0;
        }
        if (playOutsideCar && (savedStation == 1 || savedStation == 2)) {
            return savedStation;
        }
        return 0;
    }
};

}  // namespace vice_radio
