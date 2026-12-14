#pragma once

#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "mp3_station.h"

namespace vice_radio {

// Standard Windows WASAPI CLSIDs & IIDs defined inline to avoid MinGW UUID link issues
inline constexpr GUID kClsidMMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
inline constexpr GUID kIidIMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
inline constexpr GUID kIidIAudioSessionManager2 = {
    0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
inline constexpr GUID kIidIAudioSessionControl2 = {
    0xBFB7FF88, 0x7239, 0x4FC9, {0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D}};
inline constexpr GUID kIidISimpleAudioVolume = {
    0x87CE5498, 0x68D6, 0x44E5, {0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8}};

struct SpotifySnapshot {
    bool running = false;
    bool playing = false;
    bool wasapiControlled = false;
    bool active = false;
    std::string label = "Abra o Spotify no PC";
};

class SpotifyStation {
public:
    ~SpotifyStation() { shutdown(); }

    void start(const std::string& spotifyUri, const std::string& accessToken) {
        if (running_.load()) return;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            uri_ = spotifyUri;
            token_ = accessToken;
        }
        running_.store(true);
        worker_ = std::thread(&SpotifyStation::workerLoop, this);
    }

    void shutdown() {
        if (!running_.exchange(false)) return;
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            cmds_.push({CmdType::RESTORE_ON_EXIT, 0});
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void setActive(bool on) { enqueue(on ? CmdType::ACTIVATE : CmdType::DEACTIVATE, 0); }
    void togglePlayPause() { enqueue(CmdType::TOGGLE, 0); }
    void next() { enqueue(CmdType::NEXT, 0); }
    void prev() { enqueue(CmdType::PREV, 0); }
    void setVolume(int vol0to100) { enqueue(CmdType::VOLUME, std::clamp(vol0to100, 0, 100)); }

    void openSpotifyApp() {
        std::string uriCopy;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            uriCopy = uri_;
        }
        std::wstring target = uriCopy.empty() ? L"spotify:" : utf8ToWide(uriCopy);
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    SpotifySnapshot snapshot() const {
        std::lock_guard<std::mutex> lk(snapMtx_);
        return snap_;
    }

    bool isActive() const { return active_.load(); }
    bool isPlaying() const { return playing_.load(); }
    uint64_t trackChangeSeq() const { return trackChangeSeq_.load(); }

    // Safe diagnostic helper (can also be exercised from unit tests)
    static std::vector<DWORD> findSpotifyPids() {
        std::vector<DWORD> pids;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return pids;

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"Spotify.exe") == 0) {
                    pids.push_back(pe.th32ProcessID);
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return pids;
    }

private:
    enum class CmdType { ACTIVATE, DEACTIVATE, TOGGLE, NEXT, PREV, VOLUME, RESTORE_ON_EXIT };
    struct Cmd {
        CmdType type;
        int arg;
    };

    struct WinEnumCtx {
        const std::vector<DWORD>* pids = nullptr;
        HWND bestHwnd = nullptr;
        std::wstring title;
    };

    static BOOL CALLBACK enumWindowsCb(HWND hwnd, LPARAM lp) {
        auto* ctx = reinterpret_cast<WinEnumCtx*>(lp);
        if (!ctx || !ctx->pids || ctx->pids->empty()) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        bool match = false;
        for (DWORD sp : *ctx->pids) {
            if (sp == pid) {
                match = true;
                break;
            }
        }
        if (!match) return TRUE;

        int len = GetWindowTextLengthW(hwnd);
        if (len <= 0) return TRUE;
        wchar_t buf[512]{};
        GetWindowTextW(hwnd, buf, 511);
        std::wstring wt(buf);
        if (wt.empty()) return TRUE;

        // Spotify's main player window contains "Spotify" when paused or "Artist - Track" when playing.
        if (wt.find(L"Default IME") != std::wstring::npos ||
            wt.find(L"MSCTFIME") != std::wstring::npos ||
            wt.find(L"GDI+ Window") != std::wstring::npos) {
            return TRUE;
        }

        // Prefer a window whose title is "Artist - Track" over bare "Spotify"
        bool hasDash = (wt.find(L" - ") != std::wstring::npos);
        bool isSpotifyIdle = (wt == L"Spotify" || wt == L"Spotify Free" || wt == L"Spotify Premium");
        if (hasDash || isSpotifyIdle || ctx->bestHwnd == nullptr) {
            ctx->bestHwnd = hwnd;
            ctx->title = wt;
            if (hasDash) return FALSE;
        }
        return TRUE;
    }

    static bool isIdleSpotifyTitle(const std::wstring& wt) {
        return wt.empty() || wt == L"Spotify" || wt == L"Spotify Free" || wt == L"Spotify Premium";
    }

    static void sendAppCmd(HWND hwnd, WORD appCmd, BYTE fallbackVk) {
        if (hwnd && IsWindow(hwnd)) {
            DWORD_PTR res = 0;
            if (SendMessageTimeoutW(hwnd, WM_APPCOMMAND, reinterpret_cast<WPARAM>(hwnd),
                                    MAKELPARAM(0, appCmd), SMTO_ABORTIFHUNG, 150, &res)) {
                return;
            }
        }
        keybd_event(fallbackVk, 0, 0, 0);
        keybd_event(fallbackVk, 0, KEYEVENTF_KEYUP, 0);
    }

    bool applyWasapiSession(const std::vector<DWORD>& pids, float vol01, bool muted) {
        if (pids.empty()) return false;
        IMMDeviceEnumerator* pEnum = nullptr;
        HRESULT hr = CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                      kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&pEnum));
        if (FAILED(hr) || !pEnum) return false;

        IMMDevice* pDev = nullptr;
        hr = pEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &pDev);
        if (FAILED(hr) || !pDev) {
            pEnum->Release();
            return false;
        }

        IAudioSessionManager2* pMgr = nullptr;
        hr = pDev->Activate(kIidIAudioSessionManager2, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pMgr));
        if (FAILED(hr) || !pMgr) {
            pDev->Release();
            pEnum->Release();
            return false;
        }

        IAudioSessionEnumerator* pSessEnum = nullptr;
        hr = pMgr->GetSessionEnumerator(&pSessEnum);
        bool adjusted = false;
        if (SUCCEEDED(hr) && pSessEnum) {
            int count = 0;
            pSessEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* pCtrl = nullptr;
                if (FAILED(pSessEnum->GetSession(i, &pCtrl)) || !pCtrl) continue;

                IAudioSessionControl2* pCtrl2 = nullptr;
                if (SUCCEEDED(pCtrl->QueryInterface(kIidIAudioSessionControl2, reinterpret_cast<void**>(&pCtrl2))) && pCtrl2) {
                    DWORD sessPid = 0;
                    if (SUCCEEDED(pCtrl2->GetProcessId(&sessPid))) {
                        for (DWORD sp : pids) {
                            if (sp == sessPid) {
                                ISimpleAudioVolume* pVol = nullptr;
                                if (SUCCEEDED(pCtrl->QueryInterface(kIidISimpleAudioVolume, reinterpret_cast<void**>(&pVol))) && pVol) {
                                    pVol->SetMasterVolume(std::clamp(vol01, 0.0f, 1.0f), nullptr);
                                    pVol->SetMute(muted ? TRUE : FALSE, nullptr);
                                    adjusted = true;
                                    pVol->Release();
                                }
                                break;
                            }
                        }
                    }
                    pCtrl2->Release();
                }
                pCtrl->Release();
            }
            pSessEnum->Release();
        }
        pMgr->Release();
        pDev->Release();
        pEnum->Release();
        return adjusted;
    }

    // Minimal WinHTTP Web API helper (only invoked if user configures spotify_access_token)
    std::string webApiRequest(const wchar_t* method, const wchar_t* path, const std::string& token, DWORD* outStatus = nullptr) {
        if (token.empty() || !winhttpReady()) return {};
        std::wstring wtok = utf8ToWide(token);
        std::wstring hdr = L"Authorization: Bearer " + wtok + L"\r\nContent-Type: application/json\r\n";

        HINTERNET hSes = pWinHttpOpen_(L"ViceRadio/1.0", 0, nullptr, nullptr, 0);
        if (!hSes) return {};
        HINTERNET hCon = pWinHttpConnect_(hSes, L"api.spotify.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hCon) {
            pWinHttpCloseHandle_(hSes);
            return {};
        }
        HINTERNET hReq = pWinHttpOpenRequest_(hCon, method, path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
        if (!hReq) {
            pWinHttpCloseHandle_(hCon);
            pWinHttpCloseHandle_(hSes);
            return {};
        }

        std::string body;
        BOOL ok = pWinHttpSendRequest_(hReq, hdr.c_str(), static_cast<DWORD>(hdr.size()), nullptr, 0, 0, 0);
        if (ok && pWinHttpReceiveResponse_(hReq, nullptr)) {
            if (outStatus) {
                DWORD st = 0, sz = sizeof(st);
                pWinHttpQueryHeaders_(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                      nullptr, &st, &sz, nullptr);
                *outStatus = st;
            }
            DWORD avail = 0;
            while (pWinHttpQueryDataAvailable_(hReq, &avail) && avail > 0) {
                std::vector<char> chunk(avail);
                DWORD read = 0;
                if (pWinHttpReadData_(hReq, chunk.data(), avail, &read) && read > 0) {
                    body.append(chunk.data(), read);
                    if (body.size() > 65536) break;
                } else {
                    break;
                }
            }
        }
        pWinHttpCloseHandle_(hReq);
        pWinHttpCloseHandle_(hCon);
        pWinHttpCloseHandle_(hSes);
        return body;
    }

    static std::string extractJsonStringAfter(const std::string& json, const char* anchor, size_t startAt = 0) {
        size_t pos = json.find(anchor, startAt);
        if (pos == std::string::npos) return {};
        pos = json.find(':', pos + std::strlen(anchor));
        if (pos == std::string::npos) return {};
        size_t q1 = json.find('"', pos + 1);
        if (q1 == std::string::npos) return {};
        std::string out;
        for (size_t i = q1 + 1; i < json.size(); ++i) {
            char c = json[i];
            if (c == '\\' && i + 1 < json.size()) {
                out.push_back(json[++i]);
            } else if (c == '"') {
                break;
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    bool pollWebApi(const std::string& token, std::string& outLabel, bool& outPlaying) {
        DWORD st = 0;
        std::string json = webApiRequest(L"GET", L"/v1/me/player/currently-playing", token, &st);
        if (st != 200 || json.empty()) return false;

        outPlaying = (json.find("\"is_playing\":true") != std::string::npos ||
                      json.find("\"is_playing\": true") != std::string::npos);

        size_t itemPos = json.find("\"item\"");
        if (itemPos == std::string::npos) return false;
        std::string artist = extractJsonStringAfter(json, "\"name\"", json.find("\"artists\"", itemPos));
        std::string title = extractJsonStringAfter(json, "\"name\"", json.find("\"type\":\"track\"", itemPos));
        if (title.empty()) title = extractJsonStringAfter(json, "\"name\"", json.find("\"popularity\"", itemPos));
        if (!artist.empty() && !title.empty()) {
            outLabel = artist + " - " + title;
            return true;
        }
        if (!title.empty()) {
            outLabel = title;
            return true;
        }
        return false;
    }

    bool winhttpReady() {
        if (winhttpMod_) return pWinHttpOpen_ != nullptr;
        winhttpMod_ = LoadLibraryW(L"winhttp.dll");
        if (!winhttpMod_) return false;
        pWinHttpOpen_ = reinterpret_cast<decltype(WinHttpOpen)*>(GetProcAddress(winhttpMod_, "WinHttpOpen"));
        pWinHttpConnect_ = reinterpret_cast<decltype(WinHttpConnect)*>(GetProcAddress(winhttpMod_, "WinHttpConnect"));
        pWinHttpOpenRequest_ = reinterpret_cast<decltype(WinHttpOpenRequest)*>(GetProcAddress(winhttpMod_, "WinHttpOpenRequest"));
        pWinHttpSendRequest_ = reinterpret_cast<decltype(WinHttpSendRequest)*>(GetProcAddress(winhttpMod_, "WinHttpSendRequest"));
        pWinHttpReceiveResponse_ = reinterpret_cast<decltype(WinHttpReceiveResponse)*>(GetProcAddress(winhttpMod_, "WinHttpReceiveResponse"));
        pWinHttpQueryHeaders_ = reinterpret_cast<decltype(WinHttpQueryHeaders)*>(GetProcAddress(winhttpMod_, "WinHttpQueryHeaders"));
        pWinHttpQueryDataAvailable_ = reinterpret_cast<decltype(WinHttpQueryDataAvailable)*>(GetProcAddress(winhttpMod_, "WinHttpQueryDataAvailable"));
        pWinHttpReadData_ = reinterpret_cast<decltype(WinHttpReadData)*>(GetProcAddress(winhttpMod_, "WinHttpReadData"));
        pWinHttpCloseHandle_ = reinterpret_cast<decltype(WinHttpCloseHandle)*>(GetProcAddress(winhttpMod_, "WinHttpCloseHandle"));
        return pWinHttpOpen_ && pWinHttpConnect_ && pWinHttpOpenRequest_ && pWinHttpSendRequest_ &&
               pWinHttpReceiveResponse_ && pWinHttpQueryHeaders_ && pWinHttpQueryDataAvailable_ &&
               pWinHttpReadData_ && pWinHttpCloseHandle_;
    }

    void enqueue(CmdType t, int arg) {
        if (!running_.load()) {
            if (t == CmdType::VOLUME) volume_.store(arg);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            cmds_.push({t, arg});
        }
        cv_.notify_one();
    }

    void workerLoop() {
        HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ULONGLONG lastPollMs = 0;
        std::string lastLabel;

        while (running_.load()) {
            Cmd cmd{CmdType::VOLUME, 0};
            bool hasCmd = false;
            {
                std::unique_lock<std::mutex> lk(cmdMtx_);
                if (cmds_.empty()) {
                    cv_.wait_for(lk, std::chrono::milliseconds(400));
                }
                if (!cmds_.empty()) {
                    cmd = cmds_.front();
                    cmds_.pop();
                    hasCmd = true;
                }
            }

            std::vector<DWORD> pids = findSpotifyPids();
            WinEnumCtx ctx{&pids, nullptr, L""};
            if (!pids.empty()) {
                EnumWindows(enumWindowsCb, reinterpret_cast<LPARAM>(&ctx));
            }

            std::string tok;
            {
                std::lock_guard<std::mutex> lk(cfgMtx_);
                tok = token_;
            }

            if (hasCmd) {
                float vol01 = static_cast<float>(std::clamp(volume_.load(), 0, 100)) / 100.0f;
                switch (cmd.type) {
                    case CmdType::RESTORE_ON_EXIT:
                        if (active_.exchange(false) && !isIdleSpotifyTitle(ctx.title)) {
                            sendAppCmd(ctx.bestHwnd, 14 /*APPCOMMAND_MEDIA_PLAY_PAUSE*/, VK_MEDIA_PLAY_PAUSE);
                        }
                        applyWasapiSession(pids, vol01, false);
                        break;
                    case CmdType::ACTIVATE:
                        active_.store(true);
                        applyWasapiSession(pids, vol01, false);
                        if (!tok.empty()) {
                            webApiRequest(L"PUT", L"/v1/me/player/play", tok);
                        } else if (!pids.empty() && isIdleSpotifyTitle(ctx.title)) {
                            sendAppCmd(ctx.bestHwnd, 14, VK_MEDIA_PLAY_PAUSE);
                        }
                        lastPollMs = 0;
                        break;
                    case CmdType::DEACTIVATE: {
                        bool wasAct = active_.exchange(false);
                        if (wasAct) {
                            if (!tok.empty()) {
                                webApiRequest(L"PUT", L"/v1/me/player/pause", tok);
                            } else if (!pids.empty() && !isIdleSpotifyTitle(ctx.title)) {
                                sendAppCmd(ctx.bestHwnd, 14, VK_MEDIA_PLAY_PAUSE);
                            }
                            applyWasapiSession(pids, vol01, true);
                        }
                        playing_.store(false);
                        break;
                    }
                    case CmdType::TOGGLE:
                        if (!tok.empty()) {
                            webApiRequest(L"PUT", playing_.load() ? L"/v1/me/player/pause" : L"/v1/me/player/play", tok);
                        } else if (!pids.empty()) {
                            sendAppCmd(ctx.bestHwnd, 14, VK_MEDIA_PLAY_PAUSE);
                        }
                        lastPollMs = 0;
                        break;
                    case CmdType::NEXT:
                        if (!tok.empty()) {
                            webApiRequest(L"POST", L"/v1/me/player/next", tok);
                        } else if (!pids.empty()) {
                            sendAppCmd(ctx.bestHwnd, 11 /*NEXT*/, VK_MEDIA_NEXT_TRACK);
                        }
                        lastPollMs = 0;
                        break;
                    case CmdType::PREV:
                        if (!tok.empty()) {
                            webApiRequest(L"POST", L"/v1/me/player/previous", tok);
                        } else if (!pids.empty()) {
                            sendAppCmd(ctx.bestHwnd, 12 /*PREV*/, VK_MEDIA_PREV_TRACK);
                        }
                        lastPollMs = 0;
                        break;
                    case CmdType::VOLUME:
                        volume_.store(cmd.arg);
                        vol01 = static_cast<float>(cmd.arg) / 100.0f;
                        if (active_.load()) {
                            applyWasapiSession(pids, vol01, false);
                            if (!tok.empty()) {
                                wchar_t vp[64]{};
                                std::swprintf(vp, 64, L"/v1/me/player/volume?volume_percent=%d", cmd.arg);
                                webApiRequest(L"PUT", vp, tok);
                            }
                        }
                        break;
                }
            }

            ULONGLONG now = GetTickCount64();
            if (now - lastPollMs >= (tok.empty() ? 700ULL : 2000ULL)) {
                lastPollMs = now;
                SpotifySnapshot nextSnap{};
                nextSnap.running = !pids.empty();
                nextSnap.active = active_.load();

                bool apiOk = false;
                if (!tok.empty()) {
                    apiOk = pollWebApi(tok, nextSnap.label, nextSnap.playing);
                    if (apiOk) nextSnap.running = true;
                }

                if (!apiOk) {
                    if (pids.empty()) {
                        nextSnap.playing = false;
                        nextSnap.label = "Abra o Spotify no PC";
                    } else if (isIdleSpotifyTitle(ctx.title)) {
                        nextSnap.playing = false;
                        nextSnap.label = "Spotify Pausado / Pronto";
                    } else {
                        nextSnap.playing = true;
                        nextSnap.label = wideToUtf8(ctx.title);
                    }
                }

                if (nextSnap.active && nextSnap.running) {
                    float vol01 = static_cast<float>(std::clamp(volume_.load(), 0, 100)) / 100.0f;
                    nextSnap.wasapiControlled = applyWasapiSession(pids, vol01, false);
                }

                playing_.store(nextSnap.playing);
                if (nextSnap.playing && !nextSnap.label.empty() && nextSnap.label != lastLabel) {
                    lastLabel = nextSnap.label;
                    trackChangeSeq_.fetch_add(1);
                }
                {
                    std::lock_guard<std::mutex> lk(snapMtx_);
                    snap_ = std::move(nextSnap);
                }
            }
        }

        if (winhttpMod_) {
            FreeLibrary(winhttpMod_);
            winhttpMod_ = nullptr;
        }
        if (SUCCEEDED(coHr)) {
            CoUninitialize();
        }
    }

    std::atomic<bool> running_{false};
    std::atomic<bool> active_{false};
    std::atomic<bool> playing_{false};
    std::atomic<int> volume_{75};
    std::atomic<uint64_t> trackChangeSeq_{0};

    std::mutex cfgMtx_;
    std::string uri_;
    std::string token_;

    mutable std::mutex snapMtx_;
    SpotifySnapshot snap_{};

    std::mutex cmdMtx_;
    std::condition_variable cv_;
    std::queue<Cmd> cmds_;
    std::thread worker_;

    HMODULE winhttpMod_ = nullptr;
    decltype(WinHttpOpen)* pWinHttpOpen_ = nullptr;
    decltype(WinHttpConnect)* pWinHttpConnect_ = nullptr;
    decltype(WinHttpOpenRequest)* pWinHttpOpenRequest_ = nullptr;
    decltype(WinHttpSendRequest)* pWinHttpSendRequest_ = nullptr;
    decltype(WinHttpReceiveResponse)* pWinHttpReceiveResponse_ = nullptr;
    decltype(WinHttpQueryHeaders)* pWinHttpQueryHeaders_ = nullptr;
    decltype(WinHttpQueryDataAvailable)* pWinHttpQueryDataAvailable_ = nullptr;
    decltype(WinHttpReadData)* pWinHttpReadData_ = nullptr;
    decltype(WinHttpCloseHandle)* pWinHttpCloseHandle_ = nullptr;
};

}  // namespace vice_radio
