#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace vice_radio {

using LogFn = void (*)(const char*);

inline void logFmt(LogFn log, const char* fmt, ...) {
    if (!log || !fmt) return;
    char buf[512]{};
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log(buf);
}

inline bool isRangeAccessible(uintptr_t addr, size_t n, bool needWrite, bool needExec) {
    if (n == 0) return addr >= 0x10000;
    if (addr < 0x10000) return false;
    const uintptr_t end = addr + n;
    if (end < addr) return false;

    uintptr_t cur = addr;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            return false;
        }
        if (mbi.State != MEM_COMMIT) return false;
        const DWORD prot = mbi.Protect;
        if (prot == 0 || (prot & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const DWORD baseProt = prot & 0xFF;

        if (needExec) {
            if (baseProt != PAGE_EXECUTE && baseProt != PAGE_EXECUTE_READ &&
                baseProt != PAGE_EXECUTE_READWRITE && baseProt != PAGE_EXECUTE_WRITECOPY) {
                return false;
            }
        }
        if (needWrite) {
            if (baseProt != PAGE_READWRITE && baseProt != PAGE_WRITECOPY &&
                baseProt != PAGE_EXECUTE_READWRITE && baseProt != PAGE_EXECUTE_WRITECOPY) {
                return false;
            }
        } else if (!needExec) {
            if (baseProt != PAGE_READONLY && baseProt != PAGE_READWRITE &&
                baseProt != PAGE_WRITECOPY && baseProt != PAGE_EXECUTE_READ &&
                baseProt != PAGE_EXECUTE_READWRITE && baseProt != PAGE_EXECUTE_WRITECOPY) {
                return false;
            }
        }

        const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) return false;
        cur = regionEnd;
    }
    return true;
}

inline bool safeRead(uintptr_t addr, void* out, size_t n) {
    if (!out) return false;
    if (n == 0) return true;
    if (!isRangeAccessible(addr, n, false, false)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(addr), n);
    return true;
}

inline bool safeWrite(uintptr_t addr, const void* in, size_t n) {
    if (!in) return false;
    if (n == 0) return true;
    if (!isRangeAccessible(addr, n, true, false)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), in, n);
    return true;
}

inline uint64_t safeReadU64(uintptr_t addr) {
    uint64_t v = 0;
    safeRead(addr, &v, sizeof(v));
    return v;
}

inline uint32_t safeReadU32(uintptr_t addr) {
    uint32_t v = 0;
    safeRead(addr, &v, sizeof(v));
    return v;
}

inline uint16_t safeReadU16(uintptr_t addr) {
    uint16_t v = 0;
    safeRead(addr, &v, sizeof(v));
    return v;
}

inline uint8_t* findGameBase(void* (*vhGetGameBase)() = nullptr) {
    static uint8_t* g_cachedBase = nullptr;
    if (g_cachedBase) return g_cachedBase;

    if (vhGetGameBase) {
        if (void* p = vhGetGameBase()) {
            const uintptr_t up = reinterpret_cast<uintptr_t>(p);
            if (isRangeAccessible(up, 0x1000, false, false)) {
                g_cachedBase = static_cast<uint8_t*>(p);
                return g_cachedBase;
            }
        }
    }

    static ULONGLONG g_nextTry = 0;
    static int g_misses = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextTry) return nullptr;

    struct MissGuard {
        ULONGLONG ts;
        ~MissGuard() {
            if (!g_cachedBase) {
                g_nextTry = ts + (++g_misses < 3 ? 5000ULL : 60000ULL);
            }
        }
    } missGuard{now};

    constexpr uintptr_t kAnchorRva = 0x496AAF;
    static constexpr uint8_t kAnchorBytes[] = {
        0x80, 0x3D, 0, 0, 0, 0, 0x01, 0x75, 0x27, 0x48, 0x8D,
        0x0D, 0, 0, 0, 0, 0xBA, 0x90, 0xBD, 0x91, 0x17
    };
    static constexpr char kAnchorMask[] = "xx????xxxxxx????xxxxx";
    constexpr size_t kAnchorLen = sizeof(kAnchorBytes);

    HMODULE self = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&findGameBase), &self);

    const uint8_t* selfLo = reinterpret_cast<const uint8_t*>(self);
    const uint8_t* selfHi = selfLo;
    if (self) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(selfLo);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(selfLo + dos->e_lfanew);
            selfHi = selfLo + nt->OptionalHeader.SizeOfImage;
        }
    }

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uint8_t* addr = static_cast<const uint8_t*>(si.lpMinimumApplicationAddress);
    const uint8_t* end = static_cast<const uint8_t*>(si.lpMaximumApplicationAddress);

    MEMORY_BASIC_INFORMATION mbi{};
    while (addr < end && VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uint8_t* b = static_cast<const uint8_t*>(mbi.BaseAddress);
        const size_t sz = mbi.RegionSize;
        const DWORD prot = mbi.Protect & 0xFF;
        const bool exec = (prot == PAGE_EXECUTE_READ || prot == PAGE_EXECUTE_READWRITE ||
                           prot == PAGE_EXECUTE_WRITECOPY);
        const bool isSelf = (self != nullptr && b < selfHi && b + sz > selfLo);

        if (mbi.State == MEM_COMMIT && exec && !(mbi.Protect & PAGE_GUARD) && !isSelf && sz >= kAnchorLen) {
            const size_t last = sz - kAnchorLen;
            for (size_t i = 0; i <= last; ++i) {
                if (b[i] != kAnchorBytes[0]) continue;
                bool ok = true;
                for (size_t j = 1; j < kAnchorLen; ++j) {
                    if (j == 7) {
                        if (b[i + 7] != 0x75 && b[i + 7] != 0xEB) {
                            ok = false;
                            break;
                        }
                        continue;
                    }
                    if (kAnchorMask[j] == 'x' && b[i + j] != kAnchorBytes[j]) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    g_cachedBase = const_cast<uint8_t*>(b + i) - kAnchorRva;
                    return g_cachedBase;
                }
            }
        }
        if (b + sz <= addr) break;
        addr = b + sz;
    }

    return nullptr;
}

}  // namespace vice_radio
