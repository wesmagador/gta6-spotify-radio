#pragma once

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

#include "safe_mem.h"

namespace vice_radio {

template <typename T>
class SimpleComPtr {
public:
    SimpleComPtr() = default;
    ~SimpleComPtr() { reset(); }

    SimpleComPtr(const SimpleComPtr&) = delete;
    SimpleComPtr& operator=(const SimpleComPtr&) = delete;

    void reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** put() {
        reset();
        return &ptr_;
    }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

// Byte offset of 4x4 block (bx, by) in Gfx10 S4K tiled BC7 texture (4 KiB tiles of 16x16 blocks).
inline size_t tiledOffsetS4K(int bx, int by, int blocksPerRow) {
    static constexpr struct {
        bool isX;
        int bit;
    } kEq[8] = {
        {false, 0}, {false, 1}, {true, 0}, {true, 1},
        {false, 2}, {true, 2},  {false, 3}, {true, 3}
    };
    unsigned a = 0;
    for (int k = 0; k < 8; ++k) {
        const int coord = kEq[k].isX ? (bx & 15) : (by & 15);
        a |= static_cast<unsigned>((coord >> kEq[k].bit) & 1) << k;
    }
    const size_t tile = static_cast<size_t>(by / 16) * static_cast<size_t>(blocksPerRow / 16) +
                        static_cast<size_t>(bx / 16);
    return tile * 4096u + static_cast<size_t>(a) * 16u;
}

// BC7 Mode 6 block encoder (1 subset, RGBA 7.7.7.7 endpoints + p-bit each, 4-bit indices).
inline void encodeBc7Mode6Block(const int p[16][4], uint8_t out[16]) {
    static constexpr int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

    struct Fit {
        long long err = -1;
        int e0[4]{};
        int e1[4]{};
        int pb0 = 0;
        int pb1 = 0;
        int idx[16]{};
    };

    int lo[4], hi[4];
    for (int c = 0; c < 4; ++c) {
        lo[c] = 255;
        hi[c] = 0;
        for (int i = 0; i < 16; ++i) {
            lo[c] = std::min(lo[c], p[i][c]);
            hi[c] = std::max(hi[c], p[i][c]);
        }
    }

    Fit best{};
    for (int round = 0; round < 2; ++round) {
        for (int pb0 = 0; pb0 < 2; ++pb0) {
            for (int pb1 = 0; pb1 < 2; ++pb1) {
                Fit f{};
                f.pb0 = pb0;
                f.pb1 = pb1;
                int c0[4], c1[4];
                for (int c = 0; c < 4; ++c) {
                    f.e0[c] = std::clamp((lo[c] - pb0 + 1) >> 1, 0, 127);
                    f.e1[c] = std::clamp((hi[c] - pb1 + 1) >> 1, 0, 127);
                    c0[c] = (f.e0[c] << 1) | pb0;
                    c1[c] = (f.e1[c] << 1) | pb1;
                }
                int pal[16][4];
                for (int k = 0; k < 16; ++k) {
                    for (int c = 0; c < 4; ++c) {
                        pal[k][c] = ((64 - kWeights[k]) * c0[c] + kWeights[k] * c1[c] + 32) >> 6;
                    }
                }
                f.err = 0;
                for (int i = 0; i < 16; ++i) {
                    int bk = 0;
                    long long bd = -1;
                    for (int k = 0; k < 16; ++k) {
                        long long d = 0;
                        for (int c = 0; c < 4; ++c) {
                            const long long t = static_cast<long long>(p[i][c] - pal[k][c]);
                            d += t * t;
                        }
                        if (bd < 0 || d < bd) {
                            bd = d;
                            bk = k;
                        }
                    }
                    f.idx[i] = bk;
                    f.err += bd;
                }
                if (best.err < 0 || f.err < best.err) best = f;
            }
        }

        double a11 = 0.0, a12 = 0.0, a22 = 0.0;
        for (int i = 0; i < 16; ++i) {
            const double w = static_cast<double>(kWeights[best.idx[i]]) / 64.0;
            a11 += (1.0 - w) * (1.0 - w);
            a12 += (1.0 - w) * w;
            a22 += w * w;
        }
        const double det = a11 * a22 - a12 * a12;
        if (det > 1e-9) {
            for (int c = 0; c < 4; ++c) {
                double b1 = 0.0, b2 = 0.0;
                for (int i = 0; i < 16; ++i) {
                    const double w = static_cast<double>(kWeights[best.idx[i]]) / 64.0;
                    b1 += (1.0 - w) * p[i][c];
                    b2 += w * p[i][c];
                }
                lo[c] = std::clamp(static_cast<int>(std::nearbyint((a22 * b1 - a12 * b2) / det)), 0, 255);
                hi[c] = std::clamp(static_cast<int>(std::nearbyint((a11 * b2 - a12 * b1) / det)), 0, 255);
            }
        }
    }

    if (best.idx[0] >= 8) {
        for (int c = 0; c < 4; ++c) std::swap(best.e0[c], best.e1[c]);
        std::swap(best.pb0, best.pb1);
        for (int& i : best.idx) i = 15 - i;
    }

    std::memset(out, 0, 16);
    int pos = 0;
    auto put = [&](uint32_t v, int bits) {
        for (int b = 0; b < bits; ++b, ++pos) {
            if ((v >> b) & 1u) out[pos >> 3] |= static_cast<uint8_t>(1u << (pos & 7));
        }
    };
    put(1u << 6, 7);  // Mode 6
    for (int c = 0; c < 4; ++c) {
        put(static_cast<uint32_t>(best.e0[c]), 7);
        put(static_cast<uint32_t>(best.e1[c]), 7);
    }
    put(static_cast<uint32_t>(best.pb0), 1);
    put(static_cast<uint32_t>(best.pb1), 1);
    put(static_cast<uint32_t>(best.idx[0]), 3);
    for (int i = 1; i < 16; ++i) {
        put(static_cast<uint32_t>(best.idx[i]), 4);
    }
}

// Encodes square RGBA buffer (sizePx must be a multiple of 64, e.g. 256 or 128) into Gfx10 S4K BC7.
inline std::vector<uint8_t> encodeRgbaToBc7S4K(const uint8_t* rgba, int sizePx) {
    if (!rgba || sizePx < 64 || (sizePx % 64) != 0) return {};
    const int blocks = sizePx / 4;
    const size_t totalBytes = static_cast<size_t>(blocks) * static_cast<size_t>(blocks) * 16u;
    std::vector<uint8_t> tiled(totalBytes, 0);

    int px[16][4];
    for (int by = 0; by < blocks; ++by) {
        for (int bx = 0; bx < blocks; ++bx) {
            for (int i = 0; i < 16; ++i) {
                const size_t py = static_cast<size_t>(by * 4 + i / 4);
                const size_t pxx = static_cast<size_t>(bx * 4 + i % 4);
                const uint8_t* s = rgba + (py * static_cast<size_t>(sizePx) + pxx) * 4u;
                px[i][0] = s[0];
                px[i][1] = s[1];
                px[i][2] = s[2];
                px[i][3] = s[3];
            }
            encodeBc7Mode6Block(px, &tiled[tiledOffsetS4K(bx, by, blocks)]);
        }
    }
    return tiled;
}

inline bool loadImageRgbaWic(const std::wstring& path,
                             int targetSize,
                             std::vector<uint8_t>& rgba,
                             std::string& error) {
    if (path.empty() || targetSize < 64 || (targetSize % 64) != 0) {
        error = "invalid path or target size";
        return false;
    }

    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        SimpleComPtr<IWICImagingFactory> factory;
        SimpleComPtr<IWICBitmapDecoder> decoder;
        SimpleComPtr<IWICBitmapFrameDecode> frame;
        SimpleComPtr<IWICFormatConverter> converter;
        SimpleComPtr<IWICBitmapScaler> scaler;
        UINT w = 0, h = 0;
        HRESULT hr = S_OK;

        if (FAILED(hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_IWICImagingFactory,
                                         reinterpret_cast<void**>(factory.put())))) {
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "WIC factory unavailable (0x%08lX)", static_cast<unsigned long>(hr));
            error = buf;
        } else if (FAILED(hr = factory->CreateDecoderFromFilename(
                              path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                              decoder.put()))) {
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "cannot open image (0x%08lX)", static_cast<unsigned long>(hr));
            error = buf;
        } else if (FAILED(decoder->GetFrame(0, frame.put())) || FAILED(frame->GetSize(&w, &h)) || !w || !h) {
            error = "cannot decode image frame";
        } else if (FAILED(factory->CreateFormatConverter(converter.put())) ||
                   FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA,
                                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                                WICBitmapPaletteTypeCustom))) {
            error = "cannot convert image to RGBA";
        } else {
            IWICBitmapSource* src = converter.get();
            if (static_cast<int>(w) != targetSize || static_cast<int>(h) != targetSize) {
                if (FAILED(factory->CreateBitmapScaler(scaler.put())) ||
                    FAILED(scaler->Initialize(converter.get(), static_cast<UINT>(targetSize),
                                              static_cast<UINT>(targetSize),
                                              WICBitmapInterpolationModeFant))) {
                    error = "cannot resize image";
                    src = nullptr;
                } else {
                    src = scaler.get();
                }
            }
            if (src) {
                rgba.assign(static_cast<size_t>(targetSize) * static_cast<size_t>(targetSize) * 4u, 0);
                if (SUCCEEDED(src->CopyPixels(nullptr, static_cast<UINT>(targetSize * 4),
                                              static_cast<UINT>(rgba.size()), rgba.data()))) {
                    ok = true;
                } else {
                    error = "cannot copy image pixels";
                }
            }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

inline std::vector<uint8_t> encodeImageFileToBc7S4K(const std::wstring& path,
                                                    int targetSize,
                                                    std::string& error) {
    std::vector<uint8_t> rgba;
    if (!loadImageRgbaWic(path, targetSize, rgba, error)) return {};
    return encodeRgbaToBc7S4K(rgba.data(), targetSize);
}

class NativeLogoHook {
public:
    struct DsRequest {
        uint64_t options;
        void* destination;
        uint64_t page_offset;
        uint32_t destination_size;
        uint32_t pad0;
        const void* source;
        uint64_t offset;
        uint32_t source_size;
        uint32_t intermediate_size;
        uint64_t tag;
        const char* name;
    };
    static_assert(sizeof(DsRequest) == 0x48, "DirectStorage request layout");

    struct DsQueueDesc {
        uint64_t source_type;
        uint16_t capacity;
        int8_t priority;
        const char* name;
        uint64_t unknown;
    };

    struct LogoTarget {
        const char* name;
        uint64_t offset;
        uint32_t packedSize;
        uint32_t rawSize;
        int sizePx;
        std::vector<uint8_t> bc7;
        std::atomic<int> swapped{0};
        std::atomic<int> mismatched{0};
    };

    NativeLogoHook() = default;
    ~NativeLogoHook() { stop(); }

    NativeLogoHook(const NativeLogoHook&) = delete;
    NativeLogoHook& operator=(const NativeLogoHook&) = delete;

    void start(LogFn log,
               void* (*vhGetGameBase)(),
               const std::wstring& classicsPng,
               const std::wstring& topsPng) {
        if (worker_.joinable()) return;
        log_ = log;
        vhGetGameBase_ = vhGetGameBase;
        stop_.store(false, std::memory_order_release);
        g_inst_ = this;
        worker_ = std::thread(&NativeLogoHook::workerMain, this, classicsPng, topsPng);
    }

    void stop() {
        stop_.store(true, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
        removeHooks();
        if (g_inst_ == this) g_inst_ = nullptr;
    }

private:
    static constexpr uint64_t kZlib            = 1ull;
    static constexpr uint64_t kBcpack          = 0xFull << 1;
    static constexpr uint64_t kPageDestination = 1ull << 21;
    static constexpr uint64_t kMemorySource    = 1ull << 22;

    static constexpr uintptr_t kGetFactoryIatRva = 0x6793FB8;
    static constexpr int kOpenFileSlot           = 4;
    static constexpr int kCreateQueueSlot        = 10;
    static constexpr int kEnqueueSlot            = 3;

    using GetFactoryFn  = HRESULT (*)(const GUID*, void**);
    using OpenFileFn    = HRESULT (*)(void*, const wchar_t*, const GUID*, void**);
    using CreateQueueFn = HRESULT (*)(void*, const DsQueueDesc*, const GUID*, void**);
    using EnqueueFn     = void (*)(void*, const DsRequest*);

    static inline NativeLogoHook* g_inst_ = nullptr;

    LogFn log_ = nullptr;
    void* (*vhGetGameBase_)() = nullptr;
    std::thread worker_;
    std::atomic<bool> stop_{false};

    // Slot 0: VICE CLASSICS (donor 0xFD094486 radio_mudclub, 256x256 BC7)
    // Slot 1: VICE TOPS     (donor 0x914C61B6 off-wheel,     128x128 BC7)
    LogoTarget targets_[2] = {
        {"VICE CLASSICS", 0x0DE2B600ull, 55167u, 65536u, 256, {}, {0}, {0}},
        {"VICE TOPS",     0x2410C000ull, 13459u, 16384u, 128, {}, {0}, {0}},
    };

    std::atomic<OpenFileFn> openFileOrig_{nullptr};
    std::atomic<EnqueueFn> enqueueOrig_{nullptr};
    void** openFileSlot_ = nullptr;
    void** enqueueSlot_ = nullptr;
    std::atomic<void*> uiFiles_[8]{};
    std::atomic<bool> seenRead_{false};

    static bool endsWithUiPool(const wchar_t* path) {
        static constexpr wchar_t kName[] = L"ttdb_ui.ttpf";
        constexpr size_t n = sizeof(kName) / sizeof(kName[0]) - 1;
        const size_t len = std::wcslen(path);
        return len >= n && _wcsicmp(path + len - n, kName) == 0 &&
               (len == n || path[len - n - 1] == L'\\' || path[len - n - 1] == L'/');
    }

    static bool patchVtableSlot(void** slot, void* fn, void** old) {
        DWORD prot = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &prot)) return false;
        *old = InterlockedExchangePointer(slot, fn);
        DWORD ignored = 0;
        VirtualProtect(slot, sizeof(void*), prot, &ignored);
        FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
        return true;
    }

    int matchTarget(const DsRequest& r, const LogoTarget& t) const {
        if (t.bc7.size() != t.rawSize) return 0;
        if (r.offset != t.offset || r.source_size != t.packedSize || r.destination_size != t.rawSize) return 0;
        if ((r.options & (kMemorySource | kPageDestination | kBcpack)) || !(r.options & kZlib)) return 0;
        bool anyKnown = false;
        for (const auto& slot : uiFiles_) {
            void* f = slot.load(std::memory_order_acquire);
            if (!f) break;
            anyKnown = true;
            if (f == r.source) return 1;
        }
        return anyKnown ? 0 : 2;
    }

    static HRESULT hookedOpenFile(void* factory, const wchar_t* path, const GUID* iid, void** out) {
        NativeLogoHook* self = g_inst_;
        if (!self) return E_FAIL;
        const OpenFileFn orig = self->openFileOrig_.load(std::memory_order_acquire);
        const HRESULT hr = orig(factory, path, iid, out);
        if (SUCCEEDED(hr) && path && out && *out && endsWithUiPool(path)) {
            for (auto& slot : self->uiFiles_) {
                void* expected = nullptr;
                if (slot.compare_exchange_strong(expected, *out, std::memory_order_release)) break;
            }
        }
        return hr;
    }

    static void hookedEnqueue(void* queue, const DsRequest* request) {
        NativeLogoHook* self = g_inst_;
        if (!self) return;
        const EnqueueFn next = self->enqueueOrig_.load(std::memory_order_acquire);
        if (!self->seenRead_.exchange(true, std::memory_order_relaxed)) {
            logFmt(self->log_, "ViceRadio logo: DirectStorage intercept ativo");
        }
        if (request) {
            for (int i = 0; i < 2; ++i) {
                LogoTarget& t = self->targets_[i];
                if (request->offset != t.offset) continue;
                const int how = self->matchTarget(*request, t);
                if (how > 0) {
                    DsRequest mine = *request;
                    mine.options = (request->options & ~kZlib) | kMemorySource;
                    mine.source = t.bc7.data();
                    mine.offset = 0;
                    mine.source_size = t.rawSize;
                    mine.intermediate_size = 0;
                    if (t.swapped.fetch_add(1, std::memory_order_relaxed) < 4) {
                        logFmt(self->log_, "ViceRadio logo: icone customizado injetado para %s (%uB, match=%d)",
                               t.name, t.rawSize, how);
                    }
                    next(queue, &mine);
                    return;
                }
                if (t.mismatched.fetch_add(1, std::memory_order_relaxed) < 4) {
                    logFmt(self->log_, "ViceRadio logo: leitura em 0x%llX (%s) ignorada (opt=%llX src=%u dst=%u)",
                           static_cast<unsigned long long>(request->offset), t.name,
                           static_cast<unsigned long long>(request->options),
                           request->source_size, request->destination_size);
                }
            }
        }
        next(queue, request);
    }

    std::string installHooks() {
        uint8_t* const game = findGameBase(vhGetGameBase_);
        if (!game) return "base do jogo nao encontrada ainda";

        auto** const iat = reinterpret_cast<void**>(game + kGetFactoryIatRva);
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(iat), sizeof(void*), false, false)) {
            return "IAT DirectStorage ilegivel";
        }
        auto* const getFactory = reinterpret_cast<GetFactoryFn>(*iat);
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(getFactory), 1, false, true)) {
            return "DirectStorage ainda nao inicializado";
        }

        static constexpr GUID kFactoryIid = {
            0x62959D11, 0xD45F, 0x4884, {0xA0, 0xA3, 0xF7, 0x86, 0x2E, 0xA2, 0x43, 0xAE}
        };
        void* factory = nullptr;
        if (FAILED(getFactory(&kFactoryIid, &factory)) ||
            !isRangeAccessible(reinterpret_cast<uintptr_t>(factory), sizeof(void*), false, false)) {
            return "DirectStorage nao retornou factory";
        }

        auto** const factoryVt = *static_cast<void***>(factory);
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(factoryVt),
                               sizeof(void*) * (kCreateQueueSlot + 1), false, false)) {
            return "vtable factory invalida";
        }

        auto* const createQueue = reinterpret_cast<CreateQueueFn>(factoryVt[kCreateQueueSlot]);
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(createQueue), 1, false, true)) {
            return "CreateQueue invalido";
        }

        const DsQueueDesc desc{0, 128, 0, "viceradio-logo", 1};
        void* queue = nullptr;
        if (FAILED(createQueue(factory, &desc, nullptr, &queue)) ||
            !isRangeAccessible(reinterpret_cast<uintptr_t>(queue), sizeof(void*), false, false)) {
            return "DirectStorage nao criou queue";
        }

        auto** const queueVt = *static_cast<void***>(queue);
        if (!isRangeAccessible(reinterpret_cast<uintptr_t>(queueVt),
                               sizeof(void*) * (kEnqueueSlot + 1), false, false) ||
            !isRangeAccessible(reinterpret_cast<uintptr_t>(queueVt[kEnqueueSlot]), 1, false, true) ||
            !isRangeAccessible(reinterpret_cast<uintptr_t>(factoryVt[kOpenFileSlot]), 1, false, true)) {
            return "vtable queue invalida";
        }

        enqueueOrig_.store(reinterpret_cast<EnqueueFn>(queueVt[kEnqueueSlot]), std::memory_order_release);
        openFileOrig_.store(reinterpret_cast<OpenFileFn>(factoryVt[kOpenFileSlot]), std::memory_order_release);

        void* old = nullptr;
        if (!patchVtableSlot(&factoryVt[kOpenFileSlot], reinterpret_cast<void*>(&hookedOpenFile), &old)) {
            return "falha ao aplicar patch OpenFile";
        }
        openFileSlot_ = &factoryVt[kOpenFileSlot];

        if (!patchVtableSlot(&queueVt[kEnqueueSlot], reinterpret_cast<void*>(&hookedEnqueue), &old)) {
            patchVtableSlot(openFileSlot_, reinterpret_cast<void*>(openFileOrig_.load()), &old);
            openFileSlot_ = nullptr;
            return "falha ao aplicar patch EnqueueRequest";
        }
        enqueueSlot_ = &queueVt[kEnqueueSlot];
        return {};
    }

    void removeHooks() {
        void* old = nullptr;
        if (enqueueSlot_) {
            patchVtableSlot(enqueueSlot_, reinterpret_cast<void*>(enqueueOrig_.load()), &old);
            enqueueSlot_ = nullptr;
        }
        if (openFileSlot_) {
            patchVtableSlot(openFileSlot_, reinterpret_cast<void*>(openFileOrig_.load()), &old);
            openFileSlot_ = nullptr;
        }
    }

    void sleepMs(int ms) const {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!stop_.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    void workerMain(std::wstring classicsPng, std::wstring topsPng) {
        const std::wstring paths[2] = {classicsPng, topsPng};
        int readyCount = 0;
        for (int i = 0; i < 2; ++i) {
            std::string err;
            targets_[i].bc7 = encodeImageFileToBc7S4K(paths[i], targets_[i].sizePx, err);
            if (targets_[i].bc7.size() == targets_[i].rawSize) {
                ++readyCount;
                logFmt(log_, "ViceRadio logo: %s codificado em BC7 S4K (%ux%u, %zuB)",
                       targets_[i].name, targets_[i].sizePx, targets_[i].sizePx, targets_[i].bc7.size());
            } else {
                logFmt(log_, "ViceRadio logo: aviso ao carregar icone %s (%s)", targets_[i].name, err.c_str());
            }
        }
        if (readyCount == 0) return;

        for (int tries = 0; !stop_.load(std::memory_order_acquire) && tries < 60; ++tries) {
            std::string err = installHooks();
            if (err.empty()) {
                logFmt(log_, "ViceRadio logo: DirectStorage hooked com %d icone(s) prontos!", readyCount);
                return;
            }
            sleepMs(1000);
        }
        if (!stop_.load(std::memory_order_acquire)) {
            logFmt(log_, "ViceRadio logo: nao foi possivel hookar DirectStorage em 60s");
        }
    }
};

}  // namespace vice_radio
