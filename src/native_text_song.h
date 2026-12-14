#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "mp3_station.h"
#include "native_wheel.h"
#include "safe_mem.h"

namespace vice_radio {

namespace text_song_const {
inline constexpr uintptr_t kDictLookupRva = 0x4FFE10;
inline constexpr uint8_t kDictPrologue[14] = {
    0x56, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xC8, 0xF7, 0xD0, 0xA9, 0xFF, 0xFF, 0x3F, 0x00
};

inline constexpr uintptr_t kSongTextRva   = 0x4C0BBD0;
inline constexpr uintptr_t kArtistTextRva = 0x4C0BD00;
inline constexpr uint8_t kSongPrologue[17] = {
    0x56, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x01, 0x48,
    0x8B, 0x49, 0x08, 0x48, 0x89, 0x44, 0x24, 0x28
};

inline constexpr uintptr_t kStationOfRva = 0x4C08790;
inline constexpr uint8_t kStationOfPrologue[8] = {
    0x56, 0x57, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x89
};
}  // namespace text_song_const

class NativeTextSongHook {
public:
    NativeTextSongHook() = default;
    ~NativeTextSongHook() { uninstall(); }

    NativeTextSongHook(const NativeTextSongHook&) = delete;
    NativeTextSongHook& operator=(const NativeTextSongHook&) = delete;

    bool install(LogFn log, void* (*vhGetGameBase)()) {
        if (installed_) return true;
        uint8_t* base = findGameBase(vhGetGameBase);
        if (!base) {
            logFmt(log, "ViceRadio text/song: base do jogo nao encontrada ainda");
            return false;
        }
        gameBase_ = reinterpret_cast<uintptr_t>(base);
        g_inst_ = this;

        if (!mem_) {
            mem_ = static_cast<uint8_t*>(
                VirtualAlloc(nullptr, 0x8000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!mem_) {
                logFmt(log, "ViceRadio text/song: falha no VirtualAlloc");
                return false;
            }
            std::memset(mem_, 0, 0x8000);
        }

        // 1. Hook DictLookup (0x4FFE10)
        uint8_t* dictTarget = base + text_song_const::kDictLookupRva;
        uint8_t dictBytes[14]{};
        if (safeRead(reinterpret_cast<uintptr_t>(dictTarget), dictBytes, 14) &&
            std::memcmp(dictBytes, text_song_const::kDictPrologue, 14) == 0) {
            uint8_t* tramp = mem_ + 0x0000;
            std::memcpy(tramp, text_song_const::kDictPrologue, 14);
            const uint8_t jmpAbs[6] = {0xFF, 0x25, 0, 0, 0, 0};
            std::memcpy(tramp + 14, jmpAbs, 6);
            const uint64_t back = reinterpret_cast<uint64_t>(dictTarget + 14);
            std::memcpy(tramp + 20, &back, 8);
            dictOrig_ = reinterpret_cast<DictLookupFn>(tramp);

            if (patchAbsJump(dictTarget, 14, reinterpret_cast<void*>(&dictDetour))) {
                dictHooked_ = true;
                logFmt(log, "ViceRadio text: DictLookup hooked em game+%X",
                       static_cast<unsigned>(text_song_const::kDictLookupRva));
            }
        } else {
            logFmt(log, "ViceRadio text: prologo de DictLookup diferente (build diferente?)");
        }

        // 2. Hook _FIND_ENTITY_RADIO_SONG_TEXT (0x4C0BBD0) & _FIND_ENTITY_RADIO_ARTIST_TEXT (0x4C0BD00)
        uint8_t* songTarget = base + text_song_const::kSongTextRva;
        uint8_t* artistTarget = base + text_song_const::kArtistTextRva;
        uint8_t sb[17]{}, ab[17]{};
        if (safeRead(reinterpret_cast<uintptr_t>(songTarget), sb, 17) &&
            safeRead(reinterpret_cast<uintptr_t>(artistTarget), ab, 17) &&
            std::memcmp(sb, text_song_const::kSongPrologue, 17) == 0 &&
            std::memcmp(ab, text_song_const::kSongPrologue, 17) == 0) {
            songOrig_[0] = reinterpret_cast<SongTextFn>(mem_ + 0x0040);
            songOrig_[1] = reinterpret_cast<SongTextFn>(mem_ + 0x0080);

            install17Hook(songTarget, mem_ + 0x0040, reinterpret_cast<void*>(&songDetour));
            if (install17Hook(artistTarget, mem_ + 0x0080, reinterpret_cast<void*>(&artistDetour))) {
                songHooked_ = true;
                logFmt(log, "ViceRadio song: natives Song/Artist hooked em +%X / +%X",
                       static_cast<unsigned>(text_song_const::kSongTextRva),
                       static_cast<unsigned>(text_song_const::kArtistTextRva));
            }
        } else {
            logFmt(log, "ViceRadio song: prologos de Song/Artist nao coincidem");
        }

        // 3. Resolve _GET_ENTITY_RADIO_STATION impl (0x4C08790)
        uint8_t so[8]{};
        if (safeRead(gameBase_ + text_song_const::kStationOfRva, so, 8) &&
            std::memcmp(so, text_song_const::kStationOfPrologue, 8) == 0) {
            stationOf_ = reinterpret_cast<StationOfFn>(base + text_song_const::kStationOfRva);
            logFmt(log, "ViceRadio song: StationOf resolvido em game+%X",
                   static_cast<unsigned>(text_song_const::kStationOfRva));
        }

        installed_ = dictHooked_ || songHooked_;
        return installed_;
    }

    void uninstall() {
        ready_.store(false, std::memory_order_release);
        if (gameBase_) {
            if (dictHooked_) {
                restoreBytes(reinterpret_cast<uint8_t*>(gameBase_ + text_song_const::kDictLookupRva),
                             text_song_const::kDictPrologue, 14);
                dictHooked_ = false;
            }
            if (songHooked_) {
                restoreBytes(reinterpret_cast<uint8_t*>(gameBase_ + text_song_const::kSongTextRva),
                             text_song_const::kSongPrologue, 17);
                restoreBytes(reinterpret_cast<uint8_t*>(gameBase_ + text_song_const::kArtistTextRva),
                             text_song_const::kSongPrologue, 17);
                songHooked_ = false;
            }
        }
        installed_ = false;
        if (g_inst_ == this) g_inst_ = nullptr;
        if (mem_) {
            VirtualFree(mem_, 0, MEM_RELEASE);
            mem_ = nullptr;
        }
    }

    bool isReady() const { return ready_.load(std::memory_order_acquire); }
    bool isInstalled() const { return installed_; }
    uint64_t wheelOpenMs() const { return wheelOpenMs_.load(std::memory_order_relaxed); }
    uint64_t lastSongCallMs() const { return lastSongCallMs_.load(std::memory_order_relaxed); }

    uint32_t classicsLabelHash() const {
        return ready_.load(std::memory_order_acquire) ? getViceClassicsLabelHash() : kDonorClassics;
    }
    uint32_t topsLabelHash() const {
        return ready_.load(std::memory_order_acquire) ? getViceTopsLabelHash() : kDonorTops;
    }

    void setPlayerVehicleHint(uint64_t vehLo, uint64_t vehHi, int activeCustomStation /*0=none,1=classics,2=tops*/) {
        playerVehLo_.store(vehLo, std::memory_order_relaxed);
        playerVehHi_.store(vehHi, std::memory_order_relaxed);
        playerVehStation_.store(activeCustomStation, std::memory_order_relaxed);
    }

    bool tryBuildFromTemplate(LogFn log) {
        if (ready_.load(std::memory_order_acquire)) return true;
        if (!dictHooked_ || !mem_) return false;

        uintptr_t tpl = reinterpret_cast<uintptr_t>(templateObj_.load(std::memory_order_acquire));
        if (!tpl && dictOrig_ && ndicts_.load(std::memory_order_acquire) > 0) {
            const uint32_t probes[4] = {kDonorClassics, 0xF3992334u, kDonorTops, 0x2226FB22u};
            const int nd = ndicts_.load(std::memory_order_acquire);
            for (int p = 0; p < 4 && !tpl; ++p) {
                void* r = dictOrig_(0xFFFFFFFFu, probes[p]);
                if (r && validateTemplateObj(reinterpret_cast<uintptr_t>(r), nullptr) > 0) {
                    tpl = reinterpret_cast<uintptr_t>(r);
                    templateObj_.store(r, std::memory_order_release);
                    break;
                }
                for (int d = 0; d < nd && !tpl; ++d) {
                    r = dictOrig_(dicts_[d].load(std::memory_order_relaxed), probes[p]);
                    if (r && validateTemplateObj(reinterpret_cast<uintptr_t>(r), nullptr) > 0) {
                        tpl = reinterpret_cast<uintptr_t>(r);
                        templateObj_.store(r, std::memory_order_release);
                        break;
                    }
                }
            }
        }
        if (!tpl) return false;

        uint8_t obj[16]{};
        if (!safeRead(tpl, obj, 16)) return false;
        char preview[64]{};
        const int kind = validateTemplateObj(tpl, preview, sizeof(preview));
        if (!kind) return false;

        kind_ = kind;
        for (int i = 0; i < 6; ++i) {
            std::memcpy(objPtr(i), obj, 16);
            std::memset(bufPtr(i, 0), 0, kBufSize);
            std::memset(bufPtr(i, 1), 0, kBufSize);
            const uint64_t p = reinterpret_cast<uint64_t>(bufPtr(i, 0));
            std::memcpy(objPtr(i) + 8, &p, 8);
            activeBuf_[i] = 0;
        }

        // Initialize station names: "VICE CLASSICS" and "VICE TOPS"
        writeEncodedText(bufPtr(0, 0), "VICE CLASSICS");
        writeEncodedText(bufPtr(1, 0), "VICE TOPS");

        // Flush pending song metadata if any arrived before ready_
        std::string t0, a0, t1, a1;
        {
            std::lock_guard<std::mutex> lk(metaMtx_);
            t0 = lastTitle_[0].empty() ? "VICE CLASSICS" : lastTitle_[0];
            a0 = lastArtist_[0].empty() ? "MP3 LOCAL" : lastArtist_[0];
            t1 = lastTitle_[1].empty() ? "VICE TOPS" : lastTitle_[1];
            a1 = lastArtist_[1].empty() ? "SPOTIFY" : lastArtist_[1];
            lastTitle_[0].clear();
            lastArtist_[0].clear();
            lastTitle_[1].clear();
            lastArtist_[1].clear();
        }

        ready_.store(true, std::memory_order_release);
        setStationSong(0, t0, a0);
        setStationSong(1, t1, a1);

        logFmt(log, "ViceRadio text: template %s capturado (\"%s\"); nomes VICE CLASSICS & VICE TOPS prontos!",
               kind == 1 ? "UTF-8" : "UTF-16", preview);
        return true;
    }

    void setStationSong(int stationIdx /*0=classics, 1=tops*/,
                        const std::string& title,
                        const std::string& artist) {
        if (stationIdx < 0 || stationIdx > 1) return;
        {
            std::lock_guard<std::mutex> lk(metaMtx_);
            if (lastTitle_[stationIdx] == title && lastArtist_[stationIdx] == artist) return;
            lastTitle_[stationIdx] = title;
            lastArtist_[stationIdx] = artist;
        }
        if (!ready_.load(std::memory_order_acquire) || !mem_ || !kind_) return;

        const uint32_t idBase = (stationIdx == 0) ? 9910000u : 9920000u;
        const uint32_t id = idBase + (songSeq_[stationIdx]++ % 5000u);

        const std::string* texts[2] = {&title, &artist};
        for (int field = 0; field < 2; ++field) {
            const int objIdx = 2 + stationIdx * 2 + field;
            const int lblIdx = stationIdx * 2 + field;
            if (texts[field]->empty()) {
                songLabels_[lblIdx].store(0, std::memory_order_release);
                continue;
            }
            const int nextBuf = activeBuf_[objIdx] ^ 1;
            uint8_t* dst = bufPtr(objIdx, nextBuf);
            if (!writeEncodedText(dst, *texts[field])) {
                songLabels_[lblIdx].store(0, std::memory_order_release);
                continue;
            }
            InterlockedExchange64(
                reinterpret_cast<volatile LONG64*>(objPtr(objIdx) + 8),
                static_cast<LONG64>(reinterpret_cast<uintptr_t>(dst)));
            activeBuf_[objIdx] = nextBuf;

            char code[16]{};
            std::snprintf(code, sizeof(code), "%u%c", id, (field == 0) ? 'S' : 'A');
            songLabels_[lblIdx].store(joaat(code), std::memory_order_release);
        }
    }

private:
    static constexpr size_t kBufSize = 0x400;
    using DictLookupFn = void*(__fastcall*)(uint32_t dict, uint32_t hash);
    using SongTextFn   = uint32_t(__fastcall*)(const uint64_t* entity);
    using StationOfFn  = uintptr_t(__fastcall*)(uint32_t* station, const uint64_t* entity);

    static inline NativeTextSongHook* g_inst_ = nullptr;

    uintptr_t gameBase_ = 0;
    uint8_t* mem_ = nullptr;
    bool installed_ = false;
    bool dictHooked_ = false;
    bool songHooked_ = false;

    DictLookupFn dictOrig_ = nullptr;
    SongTextFn songOrig_[2]{nullptr, nullptr};
    StationOfFn stationOf_ = nullptr;

    std::atomic<void*> templateObj_{nullptr};
    std::atomic<bool> ready_{false};
    int kind_ = 0;  // 1 = UTF-8, 2 = UTF-16
    int activeBuf_[6]{};

    std::atomic<uint32_t> dicts_[8]{};
    std::atomic<int> ndicts_{0};
    std::atomic<uint32_t> songLabels_[4]{};  // [0]=C_title,[1]=C_artist,[2]=T_title,[3]=T_artist
    std::atomic<uint64_t> wheelOpenMs_{0};
    std::atomic<uint64_t> lastSongCallMs_{0};

    std::atomic<uint64_t> playerVehLo_{0};
    std::atomic<uint64_t> playerVehHi_{0};
    std::atomic<int> playerVehStation_{0};

    std::mutex metaMtx_;
    std::string lastTitle_[2];
    std::string lastArtist_[2];
    uint32_t songSeq_[2]{};

    uint8_t* objPtr(int objIdx) const { return mem_ + 0x0100 + static_cast<size_t>(objIdx) * 0x10; }
    uint8_t* bufPtr(int objIdx, int bufIdx) const {
        return mem_ + 0x1000 + (static_cast<size_t>(objIdx) * 2 + static_cast<size_t>(bufIdx)) * kBufSize;
    }

    int validateTemplateObj(uintptr_t tpl, char* preview, size_t previewLen = 0) const {
        uint64_t pair[2]{};
        if (!safeRead(tpl, pair, sizeof(pair))) return 0;
        const uint64_t vt = pair[0];
        const uintptr_t strAddr = static_cast<uintptr_t>(pair[1]);
        if (!gameBase_ || vt < gameBase_ || vt >= gameBase_ + 0x10000000ULL) return 0;

        uint8_t b[128]{};
        if (strAddr < 0x10000 || strAddr > 0x7FFFFFFFFFFFULL || !safeRead(strAddr, b, sizeof(b))) return 0;

        size_t n = 0;
        while (n < sizeof(b) && b[n] && (b[n] >= 0x20 || b[n] == '\t')) ++n;
        if (n >= 2 && n < sizeof(b) && b[n] == 0) {
            if (preview && previewLen) std::snprintf(preview, previewLen, "%.*s", static_cast<int>(n), reinterpret_cast<const char*>(b));
            return 1;
        }
        size_t w = 0;
        while (w * 2 + 1 < sizeof(b) && b[w * 2 + 1] == 0 && b[w * 2] >= 0x20) ++w;
        if (w >= 2 && w * 2 + 1 < sizeof(b) && b[w * 2] == 0 && b[w * 2 + 1] == 0) {
            if (preview && previewLen) {
                size_t k = 0;
                for (; k < w && k + 1 < previewLen; ++k) preview[k] = static_cast<char>(b[k * 2]);
                preview[k] = 0;
            }
            return 2;
        }
        return 0;
    }

    bool writeEncodedText(uint8_t* dst, const std::string& text) const {
        std::memset(dst, 0, kBufSize);
        if (kind_ == 1) {
            size_t n = text.size() < (kBufSize - 1) ? text.size() : (kBufSize - 1);
            while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
            if (n > 0) std::memcpy(dst, text.data(), n);
            return true;
        }
        const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1,
                                          reinterpret_cast<wchar_t*>(dst), static_cast<int>(kBufSize / 2 - 1));
        if (n <= 0) {
            std::wstring w(text.size() + 1, L'\0');
            const int m = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &w[0], static_cast<int>(w.size()));
            if (m <= 0) return false;
            wchar_t* ws = reinterpret_cast<wchar_t*>(dst);
            std::wcsncpy(ws, w.c_str(), kBufSize / 2 - 2);
            ws[kBufSize / 2 - 2] = 0;
        }
        return true;
    }

    static bool patchAbsJump(uint8_t* target, size_t size, void* detour) {
        if (size < 14) return false;
        uint8_t patch[32]{};
        const uint8_t jmpAbs[6] = {0xFF, 0x25, 0, 0, 0, 0};
        std::memcpy(patch, jmpAbs, 6);
        const uint64_t to = reinterpret_cast<uint64_t>(detour);
        std::memcpy(patch + 6, &to, 8);
        if (size > 14) std::memset(patch + 14, 0xCC, size - 14);

        DWORD oldProt = 0;
        if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
        std::memcpy(target, patch, size);
        FlushInstructionCache(GetCurrentProcess(), target, size);
        DWORD ignored = 0;
        VirtualProtect(target, size, oldProt, &ignored);
        return true;
    }

    static bool install17Hook(uint8_t* target, uint8_t* tramp, void* detour) {
        std::memcpy(tramp, text_song_const::kSongPrologue, 17);
        const uint8_t jmpAbs[6] = {0xFF, 0x25, 0, 0, 0, 0};
        std::memcpy(tramp + 17, jmpAbs, 6);
        const uint64_t back = reinterpret_cast<uint64_t>(target + 17);
        std::memcpy(tramp + 23, &back, 8);
        return patchAbsJump(target, 17, detour);
    }

    static void restoreBytes(uint8_t* target, const uint8_t* orig, size_t n) {
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(target), n, false, true)) return;
        DWORD oldProt = 0;
        if (VirtualProtect(target, n, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(target, orig, n);
            FlushInstructionCache(GetCurrentProcess(), target, n);
            DWORD ignored = 0;
            VirtualProtect(target, n, oldProt, &ignored);
        }
    }

    static void* __fastcall dictDetour(uint32_t dict, uint32_t hash) {
        NativeTextSongHook* self = g_inst_;
        if (!self || !self->dictOrig_) return nullptr;

        {
            const int n = self->ndicts_.load(std::memory_order_relaxed);
            bool seen = false;
            for (int i = 0; i < n && !seen; ++i) {
                seen = (self->dicts_[i].load(std::memory_order_relaxed) == dict);
            }
            if (!seen && n < 8) {
                self->dicts_[n].store(dict, std::memory_order_relaxed);
                self->ndicts_.store(n + 1, std::memory_order_release);
            }
        }

        constexpr uint32_t kWheelOpenLabel = 0x6CE078BDu;
        if (hash == kWheelOpenLabel) {
            self->wheelOpenMs_.store(GetTickCount64(), std::memory_order_relaxed);
        }

        if (self->ready_.load(std::memory_order_acquire) && self->mem_) {
            if (hash == getViceClassicsLabelHash()) return self->objPtr(0);
            if (hash == getViceTopsLabelHash()) return self->objPtr(1);
            for (int i = 0; i < 4; ++i) {
                if (hash && hash == self->songLabels_[i].load(std::memory_order_acquire)) {
                    return self->objPtr(2 + i);
                }
            }
        }

        void* r = self->dictOrig_(dict, hash);
        if (r && !self->templateObj_.load(std::memory_order_relaxed) &&
            (hash == kDonorClassics || hash == 0xF3992334u || hash == kDonorTops || hash == 0x2226FB22u)) {
            if (self->validateTemplateObj(reinterpret_cast<uintptr_t>(r), nullptr) > 0) {
                self->templateObj_.store(r, std::memory_order_release);
            }
        }
        return r;
    }

    uint32_t songAnswer(int which, const uint64_t* entity) {
        const uint32_t r = songOrig_[which] ? songOrig_[which](entity) : 0;
        if (!entity || !isRangeAccessible(reinterpret_cast<uintptr_t>(entity), 16, false, false)) {
            return r;
        }
        lastSongCallMs_.store(GetTickCount64(), std::memory_order_relaxed);

        const uint64_t lo = entity[0], hi = entity[1];
        if (!(lo | hi)) return r;

        uint32_t stHash = 0;
        if (stationOf_) {
            stationOf_(&stHash, entity);
        } else {
            const uint64_t pLo = playerVehLo_.load(std::memory_order_relaxed);
            const uint64_t pHi = playerVehHi_.load(std::memory_order_relaxed);
            if ((pLo | pHi) && lo == pLo && hi == pHi) {
                const int hint = playerVehStation_.load(std::memory_order_relaxed);
                if (hint == 1) stHash = kViceClassicsHash;
                else if (hint == 2) stHash = kViceTopsHash;
            }
        }

        int stIdx = -1;
        if (stHash == kViceClassicsHash) stIdx = 0;
        else if (stHash == kViceTopsHash) stIdx = 1;
        else return r;

        if (!ready_.load(std::memory_order_acquire)) return r;
        const uint32_t lbl = songLabels_[stIdx * 2 + (which == 1 ? 1 : 0)].load(std::memory_order_acquire);
        return lbl ? lbl : r;
    }

    static uint32_t __fastcall songDetour(const uint64_t* entity) {
        return g_inst_ ? g_inst_->songAnswer(0, entity) : 0;
    }
    static uint32_t __fastcall artistDetour(const uint64_t* entity) {
        return g_inst_ ? g_inst_->songAnswer(1, entity) : 0;
    }
};

}  // namespace vice_radio
