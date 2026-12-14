#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifndef VICERADIO_NO_MF
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <winhttp.h>
#endif

#include "mp3_station.h"
#include "spatial_audio.h"

namespace vice_radio {

enum class SpotifyMode {
    Premium = 0,
    Free = 1,
};

inline SpotifyMode parseSpotifyMode(const std::string& val) {
    std::string lower;
    lower.reserve(val.size());
    for (char c : val) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (lower == "free") return SpotifyMode::Free;
    return SpotifyMode::Premium;  // "premium" is default
}

inline const char* spotifyModeToString(SpotifyMode m) {
    return (m == SpotifyMode::Free) ? "free" : "premium";
}

inline std::string extractSpotifyPlaylistId(const std::string& input) {
    std::string s = trimUtf8(input);
    const std::string kDefault = "37i9dQZF1DXcBWIGoYBM5M";  // Today's Top Hits
    if (s.empty()) return kDefault;

    size_t pos = s.find("playlist/");
    if (pos != std::string::npos) {
        pos += 9;
    } else {
        size_t posUri = s.find("playlist:");
        if (posUri != std::string::npos) {
            pos = posUri + 9;
        } else {
            pos = 0;
        }
    }

    std::string id;
    while (pos < s.size() && std::isalnum(static_cast<unsigned char>(s[pos]))) {
        id.push_back(s[pos]);
        ++pos;
    }
    if (id.size() >= 10 && id.size() <= 40) return id;
    return kDefault;
}

struct SpotifyEmbedTrack {
    std::string title;
    std::string artist;
    std::string previewUrl;
};

namespace detail {

inline void appendUtf8Codepoint(uint32_t cp, std::string& out) {
    if (cp == 0x00A0) {
        out.push_back(' ');  // Replace NBSP so bitmap game fonts draw a normal space.
        return;
    }
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline std::string unescapeJsonString(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            char next = raw[++i];
            switch (next) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back(' '); break;
                case 'r': break;
                case 't': out.push_back(' '); break;
                case 'u': {
                    if (i + 4 < raw.size()) {
                        int d0 = hexVal(raw[i + 1]);
                        int d1 = hexVal(raw[i + 2]);
                        int d2 = hexVal(raw[i + 3]);
                        int d3 = hexVal(raw[i + 4]);
                        if (d0 >= 0 && d1 >= 0 && d2 >= 0 && d3 >= 0) {
                            uint32_t cp = static_cast<uint32_t>((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
                            i += 4;
                            appendUtf8Codepoint(cp, out);
                            break;
                        }
                    }
                    out.push_back('u');
                    break;
                }
                default: out.push_back(next); break;
            }
        } else {
            out.push_back(raw[i]);
        }
    }
    return trimUtf8(out);
}

inline size_t findJsonStringEnd(const std::string& s, size_t startQuotePlus1) {
    for (size_t i = startQuotePlus1; i < s.size(); ++i) {
        if (s[i] == '\\') {
            ++i;
            continue;
        }
        if (s[i] == '"') return i;
    }
    return std::string::npos;
}

inline std::string extractJsonFieldString(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\":\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return {};
    size_t valStart = pos + needle.size();
    size_t valEnd = findJsonStringEnd(obj, valStart);
    if (valEnd == std::string::npos) return {};
    return unescapeJsonString(obj.substr(valStart, valEnd - valStart));
}

inline std::string escapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': break;
            case '\t': out += " "; break;
            default:
                if (c >= 32) out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

}  // namespace detail

inline std::vector<SpotifyEmbedTrack> parseSpotifyEmbedHtml(const std::string& html) {
    std::vector<SpotifyEmbedTrack> out;
    size_t tlPos = html.find("\"trackList\":[");
    if (tlPos == std::string::npos) return out;
    size_t arrStart = tlPos + 12;  // points at '['

    // Find matching ']' for trackList array while tracking string escapes.
    size_t i = arrStart + 1;
    bool inStr = false;
    while (i < html.size()) {
        char c = html[i];
        if (inStr) {
            if (c == '\\') {
                i += 2;
                continue;
            }
            if (c == '"') inStr = false;
            ++i;
            continue;
        }
        if (c == '"') {
            inStr = true;
            ++i;
            continue;
        }
        if (c == ']') break;
        if (c == '{') {
            size_t objStart = i;
            int depth = 1;
            ++i;
            while (i < html.size() && depth > 0) {
                char oc = html[i];
                if (inStr) {
                    if (oc == '\\') {
                        i += 2;
                        continue;
                    }
                    if (oc == '"') inStr = false;
                    ++i;
                    continue;
                }
                if (oc == '"') inStr = true;
                else if (oc == '{') ++depth;
                else if (oc == '}') --depth;
                ++i;
            }
            std::string obj = html.substr(objStart, i - objStart);
            SpotifyEmbedTrack tr{};
            tr.title = detail::extractJsonFieldString(obj, "title");
            tr.artist = detail::extractJsonFieldString(obj, "subtitle");
            size_t apPos = obj.find("\"audioPreview\":{");
            if (apPos != std::string::npos) {
                std::string sub = obj.substr(apPos);
                tr.previewUrl = detail::extractJsonFieldString(sub, "url");
            }
            if (!tr.previewUrl.empty() && !tr.title.empty()) {
                out.push_back(std::move(tr));
            }
            continue;
        }
        ++i;
    }
    return out;
}

#ifndef VICERADIO_NO_MF

class SpotifyDirectStation {
public:
    using TokenSaveCallback = std::function<void(const std::string& refreshToken)>;

    ~SpotifyDirectStation() { shutdown(); }

    void configure(SpotifyMode mode,
                   const std::string& playlistInput,
                   const std::string& clientId,
                   const std::string& refreshToken,
                   int localPort,
                   TokenSaveCallback onTokenSaved) {
        std::lock_guard<std::mutex> lk(cfgMtx_);
        mode_ = mode;
        playlistId_ = extractSpotifyPlaylistId(playlistInput);
        clientId_ = trimUtf8(clientId);
        refreshToken_ = trimUtf8(refreshToken);
        port_ = (localPort >= 1024 && localPort <= 65535) ? localPort : 27654;
        tokenSaveCb_ = std::move(onTokenSaved);
    }

    void start() {
        if (running_.load()) return;
        running_.store(true);
        freePlayer_.start();
        worker_ = std::thread(&SpotifyDirectStation::workerLoop, this);
    }

    void shutdown() {
        if (!running_.exchange(false)) return;
        hasFreeLoaded_.store(false);
        cv_.notify_all();
        if (httpThread_.joinable()) httpThread_.join();
        if (worker_.joinable()) worker_.join();
        freePlayer_.shutdown();
        closeEdgeHelper();
    }

    void play() {
        bool firstActivate = !wantActive_.exchange(true);
        wantPaused_.store(false);
        if (firstActivate && usingPremiumSdk()) {
            launchEdgeRequested_.store(true);
        }
        if (!usingPremiumSdk()) {
            if (hasFreeLoaded_.load() && freePlayer_.isPaused()) {
                freePlayer_.setPaused(false);
            } else if (!hasFreeLoaded_.load() || !freePlayer_.isPlaying()) {
                enqueueFreeCmd(FreeCmd::PLAY);
            }
        }
        cv_.notify_one();
    }

    void pause() {
        wantPaused_.store(true);
        if (!usingPremiumSdk()) {
            freePlayer_.setPaused(true);
        }
        cv_.notify_one();
    }

    void stop() {
        wantActive_.store(false);
        wantPaused_.store(false);
        hasFreeLoaded_.store(false);
        if (!usingPremiumSdk()) {
            freePlayer_.stop();
        }
        cv_.notify_one();
    }

    void togglePlayPause() {
        if (!wantActive_.load()) {
            play();
            return;
        }
        bool nowPaused = !wantPaused_.load();
        if (nowPaused) {
            pause();
        } else {
            wantPaused_.store(false);
            if (!usingPremiumSdk()) freePlayer_.setPaused(false);
        }
    }

    void next() {
        if (usingPremiumSdk()) {
            std::lock_guard<std::mutex> lk(cmdStrMtx_);
            pendingSdkCmd_ = "next";
            sdkCmdSeq_.fetch_add(1);
        } else {
            enqueueFreeCmd(FreeCmd::NEXT);
        }
    }

    void prev() {
        if (usingPremiumSdk()) {
            std::lock_guard<std::mutex> lk(cmdStrMtx_);
            pendingSdkCmd_ = "prev";
            sdkCmdSeq_.fetch_add(1);
        } else {
            enqueueFreeCmd(FreeCmd::PREV);
        }
    }

    void ensurePlaylistPrefetched() {
        if (usingPremiumSdk()) return;
        std::lock_guard<std::mutex> lk(freeTracksMtx_);
        if (freeTracks_.empty() && !prefetchQueued_.exchange(true)) {
            enqueueFreeCmd(FreeCmd::PREFETCH_ONLY);
        }
    }

    void rescan() {
        if (!usingPremiumSdk()) {
            prefetchQueued_.store(false);
            enqueueFreeCmd(FreeCmd::FETCH_PLAYLIST);
        }
    }

    void setShuffle(bool s) { shuffle_.store(s); }
    bool isShuffle() const { return shuffle_.load(); }
    bool isPaused() const { return wantActive_.load() && wantPaused_.load(); }

    void setVolume01(float vol01) {
        setSpatial(std::clamp(vol01, 0.0f, 1.0f), 0.0f, 0.0f);
    }

    void setSpatial(float gain, float pan, float muffle) {
        gain_.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
        pan_.store(std::clamp(pan, -1.0f, 1.0f), std::memory_order_relaxed);
        muffle_.store(std::clamp(muffle, 0.0f, 1.0f), std::memory_order_relaxed);
        if (!usingPremiumSdk()) {
            freePlayer_.setSpatial(gain, pan, muffle);
        }
    }

    std::vector<std::string> getTrackLabels() const {
        if (usingPremiumSdk()) {
            std::vector<std::string> out;
            out.push_back("[Spotify Premium SDK] " + currentTrackLabel());
            return out;
        }
        std::lock_guard<std::mutex> lk(freeTracksMtx_);
        std::vector<std::string> out;
        out.reserve(freeTracks_.size());
        for (const auto& t : freeTracks_) {
            out.push_back(t.artist.empty() ? t.title : (t.artist + " - " + t.title));
        }
        return out;
    }

    int currentTrackIndex() const {
        if (usingPremiumSdk()) return wantActive_.load() ? 0 : -1;
        std::lock_guard<std::mutex> lk(freeTracksMtx_);
        if (freeTracks_.empty() || freeOrder_.empty() || !hasFreeLoaded_.load()) return -1;
        return static_cast<int>(freeOrder_[freePos_ % freeOrder_.size()]);
    }

    void playTrackByIndex(size_t trackIndex) {
        if (usingPremiumSdk()) {
            play();
            return;
        }
        {
            std::lock_guard<std::mutex> lk(freeTracksMtx_);
            if (trackIndex >= freeTracks_.size()) return;
            requestedTrackIdx_.store(static_cast<int>(trackIndex));
        }
        wantActive_.store(true);
        wantPaused_.store(false);
        enqueueFreeCmd(FreeCmd::PLAY_INDEX);
        cv_.notify_one();
    }

    void tick() {
        if (!running_.load() || !wantActive_.load() || wantPaused_.load()) return;
        if (!usingPremiumSdk() && freePlayer_.consumeTrackEnded()) {
            enqueueFreeCmd(FreeCmd::NEXT);
        }
    }

    bool usingPremiumSdk() const {
        std::lock_guard<std::mutex> lk(cfgMtx_);
        return (mode_ == SpotifyMode::Premium) && !clientId_.empty();
    }

    bool isPlaying() const { return wantActive_.load() && !wantPaused_.load(); }

    std::string modeBadge() const {
        std::lock_guard<std::mutex> lk(cfgMtx_);
        if (mode_ == SpotifyMode::Premium) {
            return clientId_.empty() ? "SPOTIFY PREMIUM (SEM CLIENT_ID -> STREAM DIRETO)" : "SPOTIFY PREMIUM";
        }
        return "SPOTIFY FREE";
    }

    std::string currentTrackLabel() const {
        std::lock_guard<std::mutex> lk(labelMtx_);
        return curTrackLabel_;
    }

    std::string currentTrackTitle() const {
        std::lock_guard<std::mutex> lk(labelMtx_);
        return curTitle_;
    }

    std::string currentTrackArtist() const {
        std::lock_guard<std::mutex> lk(labelMtx_);
        return curArtist_;
    }

private:
    enum class FreeCmd { PREFETCH_ONLY, FETCH_PLAYLIST, PLAY, PLAY_INDEX, NEXT, PREV };

    mutable std::mutex cfgMtx_;
    SpotifyMode mode_ = SpotifyMode::Premium;
    std::string playlistId_ = "37i9dQZF1DXcBWIGoYBM5M";
    std::string clientId_;
    std::string refreshToken_;
    int port_ = 27654;
    TokenSaveCallback tokenSaveCb_;

    std::atomic<bool> running_{false};
    std::atomic<bool> wantActive_{false};
    std::atomic<bool> wantPaused_{false};
    std::atomic<bool> shuffle_{true};
    std::atomic<bool> launchEdgeRequested_{false};
    std::atomic<bool> hasFreeLoaded_{false};
    std::atomic<bool> prefetchQueued_{false};
    std::atomic<int> requestedTrackIdx_{-1};

    std::atomic<float> gain_{0.8f};
    std::atomic<float> pan_{0.0f};
    std::atomic<float> muffle_{0.0f};

    std::mutex cmdStrMtx_;
    std::string pendingSdkCmd_;
    std::atomic<uint64_t> sdkCmdSeq_{0};

    mutable std::mutex labelMtx_;
    std::string curTrackLabel_ = "Vice Tops - Conectando ao Spotify...";
    std::string curTitle_ = "Conectando ao Spotify...";
    std::string curArtist_ = "Vice Tops";

    std::mutex freeMtx_;
    std::condition_variable cv_;
    std::queue<FreeCmd> freeQueue_;

    mutable std::mutex freeTracksMtx_;
    std::vector<SpotifyEmbedTrack> freeTracks_;
    std::vector<size_t> freeOrder_;
    size_t freePos_ = 0;
    std::wstring tempDir_;
    int tempFileSeq_ = 0;
    std::wstring lastTempFile_;

    SpatialMp3Player freePlayer_;
    std::thread worker_;
    std::thread httpThread_;

    DWORD edgePid_ = 0;
    HANDLE edgeProc_ = nullptr;
    ULONGLONG lastWasapiUpdateMs_ = 0;

    void setLabel(const std::string& s) {
        std::lock_guard<std::mutex> lk(labelMtx_);
        curTrackLabel_ = s;
        size_t dash = s.find(" - ");
        if (dash != std::string::npos) {
            curArtist_ = trimUtf8(s.substr(0, dash));
            curTitle_ = trimUtf8(s.substr(dash + 3));
        } else {
            curTitle_ = s;
            curArtist_ = "Spotify";
        }
    }

    void setTrackMeta(const std::string& title, const std::string& artist) {
        std::lock_guard<std::mutex> lk(labelMtx_);
        curTitle_ = title.empty() ? "Vice Tops" : title;
        curArtist_ = artist.empty() ? "Spotify" : artist;
        curTrackLabel_ = artist.empty() ? curTitle_ : (curArtist_ + " - " + curTitle_);
    }

    void enqueueFreeCmd(FreeCmd c) {
        {
            std::lock_guard<std::mutex> lk(freeMtx_);
            freeQueue_.push(c);
        }
        cv_.notify_one();
    }

    static bool winHttpGetBytes(const std::wstring& host,
                                const std::wstring& path,
                                std::string& outBody) {
        outBody.clear();
        HINTERNET hSes = WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) ViceRadio/2.0",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSes) return false;

        HINTERNET hCon = WinHttpConnect(hSes, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hCon) {
            WinHttpCloseHandle(hSes);
            return false;
        }

        HINTERNET hReq = WinHttpOpenRequest(hCon, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
        if (!hReq) {
            WinHttpCloseHandle(hCon);
            WinHttpCloseHandle(hSes);
            return false;
        }

        WinHttpSetTimeouts(hReq, 6000, 6000, 8000, 12000);
        bool ok = false;
        if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD status = 0;
            DWORD sz = sizeof(status);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status >= 200 && status < 300) {
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                    std::string chunk(avail, '\0');
                    DWORD readBytes = 0;
                    if (WinHttpReadData(hReq, &chunk[0], avail, &readBytes) && readBytes > 0) {
                        chunk.resize(readBytes);
                        outBody.append(chunk);
                    } else {
                        break;
                    }
                    avail = 0;
                }
                ok = !outBody.empty();
            }
        }

        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hCon);
        WinHttpCloseHandle(hSes);
        return ok;
    }

    static bool splitHttpsUrl(const std::string& url, std::wstring& host, std::wstring& path) {
        const std::string prefix = "https://";
        if (url.rfind(prefix, 0) != 0) return false;
        size_t s = prefix.size();
        size_t slash = url.find('/', s);
        std::string h = (slash == std::string::npos) ? url.substr(s) : url.substr(s, slash - s);
        std::string p = (slash == std::string::npos) ? "/" : url.substr(slash);
        host = utf8ToWide(h);
        path = utf8ToWide(p);
        return !host.empty();
    }

    bool ensureFreePlaylistLoaded() {
        {
            std::lock_guard<std::mutex> lk(freeTracksMtx_);
            if (!freeTracks_.empty()) return true;
        }
        std::string plId;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            plId = playlistId_;
        }
        setLabel("Carregando playlist Spotify...");
        std::string html;
        if (!winHttpGetBytes(L"open.spotify.com", L"/embed/playlist/" + utf8ToWide(plId), html)) {
            setLabel("Sem conexao ao Spotify (" + plId + ")");
            return false;
        }
        auto parsed = parseSpotifyEmbedHtml(html);
        if (parsed.empty()) {
            setLabel("Playlist sem previews no Spotify");
            return false;
        }
        std::lock_guard<std::mutex> lk(freeTracksMtx_);
        freeTracks_.swap(parsed);
        freeOrder_.resize(freeTracks_.size());
        for (size_t i = 0; i < freeTracks_.size(); ++i) freeOrder_[i] = i;
        if (shuffle_.load() && freeOrder_.size() > 1) {
            std::mt19937 rng(static_cast<uint32_t>(GetTickCount64()));
            std::shuffle(freeOrder_.begin(), freeOrder_.end(), rng);
        }
        freePos_ = 0;
        return true;
    }

    void playFreeAtCurrent() {
        if (!ensureFreePlaylistLoaded()) return;
        if (tempDir_.empty()) {
            wchar_t tmp[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tmp);
            tempDir_ = std::wstring(tmp) + L"ViceRadio";
            CreateDirectoryW(tempDir_.c_str(), nullptr);
        }

        size_t tries = 1;
        {
            std::lock_guard<std::mutex> lk(freeTracksMtx_);
            tries = std::min<size_t>(3, freeOrder_.size());
        }
        for (size_t attempt = 0; attempt < tries && running_.load(); ++attempt) {
            SpotifyEmbedTrack tr{};
            {
                std::lock_guard<std::mutex> lk(freeTracksMtx_);
                if (freeOrder_.empty() || freeTracks_.empty()) return;
                size_t idx = freeOrder_[freePos_ % freeOrder_.size()];
                tr = freeTracks_[idx];
            }
            setTrackMeta(tr.title, tr.artist);

            std::wstring host, path;
            std::string mp3Bytes;
            if (splitHttpsUrl(tr.previewUrl, host, path) && winHttpGetBytes(host, path, mp3Bytes)) {
                ++tempFileSeq_;
                std::wstring localMp3 = tempDir_ + L"\\sp_" + std::to_wstring(tempFileSeq_) + L".mp3";
                HANDLE hf = CreateFileW(localMp3.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hf != INVALID_HANDLE_VALUE) {
                    DWORD written = 0;
                    WriteFile(hf, mp3Bytes.data(), static_cast<DWORD>(mp3Bytes.size()), &written, nullptr);
                    CloseHandle(hf);
                    if (!lastTempFile_.empty() && lastTempFile_ != localMp3) {
                        DeleteFileW(lastTempFile_.c_str());
                    }
                    lastTempFile_ = localMp3;
                    freePlayer_.setSpatial(gain_.load(), pan_.load(), muffle_.load());
                    freePlayer_.playFile(localMp3);
                    hasFreeLoaded_.store(true);
                    if (wantPaused_.load()) freePlayer_.setPaused(true);
                    return;
                }
            }
            std::lock_guard<std::mutex> lk(freeTracksMtx_);
            if (!freeOrder_.empty()) freePos_ = (freePos_ + 1) % freeOrder_.size();
        }
    }

    // ---- Edge + Loopback Web Playback SDK (Spotify Premium) ----

    static std::wstring findEdgeExe() {
        const wchar_t* candidates[] = {
            L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
            L"C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe",
        };
        for (const wchar_t* p : candidates) {
            if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return p;
        }
        return {};
    }

    void closeEdgeHelper() {
        if (edgeProc_) {
            if (WaitForSingleObject(edgeProc_, 0) == WAIT_TIMEOUT) {
                TerminateProcess(edgeProc_, 0);
                WaitForSingleObject(edgeProc_, 1500);
            }
            CloseHandle(edgeProc_);
            edgeProc_ = nullptr;
            edgePid_ = 0;
        }
    }

    void launchEdgeIfNeeded() {
        if (edgeProc_ && WaitForSingleObject(edgeProc_, 0) == WAIT_TIMEOUT) return;
        std::wstring exe = findEdgeExe();
        if (exe.empty()) {
            setLabel("Edge nao encontrado; instale MS Edge para Premium");
            return;
        }

        wchar_t localApp[MAX_PATH]{};
        GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
        std::wstring profile = std::wstring(localApp) + L"\\ViceRadioEdge";
        CreateDirectoryW(profile.c_str(), nullptr);

        int port = 27654;
        bool hasToken = false;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            port = port_;
            hasToken = !refreshToken_.empty();
        }

        std::wstring cmd = L"\"" + exe + L"\" --app=http://127.0.0.1:" + std::to_wstring(port) +
                           L"/player --user-data-dir=\"" + profile +
                           L"\" --window-size=440,320 --autoplay-policy=no-user-gesture-required";

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = hasToken ? SW_SHOWMINNOACTIVE : SW_SHOWNORMAL;

        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        if (CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                           0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            edgeProc_ = pi.hProcess;
            edgePid_ = pi.dwProcessId;
        }
    }

    static bool isProcessInSubtree(DWORD pid, DWORD rootPid) {
        if (pid == 0 || rootPid == 0) return false;
        if (pid == rootPid) return true;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        bool match = false;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        DWORD cur = pid;
        for (int depth = 0; depth < 4 && cur != 0; ++depth) {
            DWORD parent = 0;
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ProcessID == cur) {
                        parent = pe.th32ParentProcessID;
                        break;
                    }
                } while (Process32NextW(snap, &pe));
            }
            if (parent == rootPid) {
                match = true;
                break;
            }
            if (parent == cur) break;
            cur = parent;
        }
        CloseHandle(snap);
        return match;
    }

    void applyWasapiBalanceToEdge(float pan) {
        if (edgePid_ == 0) return;
        IMMDeviceEnumerator* en = nullptr;
        IMMDevice* dev = nullptr;
        IAudioSessionManager2* mgr = nullptr;
        IAudioSessionEnumerator* sesEnum = nullptr;

        if (FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                    IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&en))) ||
            !en) {
            return;
        }
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev)) && dev) {
            if (SUCCEEDED(dev->Activate(IID_IAudioSessionManager2, CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(&mgr))) &&
                mgr) {
                if (SUCCEEDED(mgr->GetSessionEnumerator(&sesEnum)) && sesEnum) {
                    int count = 0;
                    sesEnum->GetCount(&count);
                    float theta = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * 0.25f * 3.14159265f;
                    float chVol[2] = {
                        std::clamp(std::cos(theta) * 1.41421356f, 0.0f, 1.0f),
                        std::clamp(std::sin(theta) * 1.41421356f, 0.0f, 1.0f),
                    };
                    for (int i = 0; i < count; ++i) {
                        IAudioSessionControl* ctrl = nullptr;
                        if (SUCCEEDED(sesEnum->GetSession(i, &ctrl)) && ctrl) {
                            IAudioSessionControl2* ctrl2 = nullptr;
                            if (SUCCEEDED(ctrl->QueryInterface(IID_IAudioSessionControl2,
                                                               reinterpret_cast<void**>(&ctrl2))) &&
                                ctrl2) {
                                DWORD spid = 0;
                                ctrl2->GetProcessId(&spid);
                                if (isProcessInSubtree(spid, edgePid_)) {
                                    IChannelAudioVolume* cav = nullptr;
                                    if (SUCCEEDED(ctrl->QueryInterface(IID_IChannelAudioVolume,
                                                                       reinterpret_cast<void**>(&cav))) &&
                                        cav) {
                                        UINT32 nch = 0;
                                        if (SUCCEEDED(cav->GetChannelCount(&nch)) && nch >= 2) {
                                            cav->SetAllVolumes(2, chVol, nullptr);
                                        }
                                        cav->Release();
                                    }
                                }
                                ctrl2->Release();
                            }
                            ctrl->Release();
                        }
                    }
                    sesEnum->Release();
                }
                mgr->Release();
            }
            dev->Release();
        }
        en->Release();
    }

    std::string buildPlayerHtml() const {
        std::string cid, plId, rt;
        int port = 27654;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            cid = detail::escapeJson(clientId_);
            plId = detail::escapeJson(playlistId_);
            rt = detail::escapeJson(refreshToken_);
            port = port_;
        }

        std::string html;
        html += "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Vice Tops - Spotify</title>"
                "<style>body{background:#0d0914;color:#fff;font-family:Segoe UI,sans-serif;padding:18px;margin:0}"
                "h2{color:#1db954;margin:0 0 8px}p{color:#cbb;font-size:13px}"
                "button{background:#1db954;color:#000;border:0;border-radius:20px;padding:10px 20px;font-weight:700;cursor:pointer}</style>"
                "</head><body><h2>VICE TOPS — Spotify Premium</h2>"
                "<p id='st'>Inicializando...</p><div id='btnBox' style='display:none'>"
                "<button onclick='startLogin()'>Conectar Conta Spotify Premium</button></div>"
                "<script src='https://sdk.scdn.co/spotify-player.js'></script><script>\n";
        html += "const CID='" + cid + "';\n";
        html += "const PL='spotify:playlist:" + plId + "';\n";
        html += "const REDIRECT='http://127.0.0.1:" + std::to_string(port) + "/callback';\n";
        html += "const SAVED_RT='" + rt + "';\n";
        html += R"JS(
const st = document.getElementById('st');
let token = localStorage.getItem('vr_at') || '';
let rt = SAVED_RT || localStorage.getItem('vr_rt') || '';
let devId = '';
let player = null;
let lastSeq = -1;
let transferred = false;

function b64u(buf){ return btoa(String.fromCharCode(...new Uint8Array(buf))).replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''); }
async function startLogin(){
  const raw = new Uint8Array(48); crypto.getRandomValues(raw);
  const verifier = b64u(raw); localStorage.setItem('vr_ver', verifier);
  const hash = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(verifier));
  const challenge = b64u(hash);
  const scope = 'streaming user-read-email user-read-private user-modify-playback-state user-read-playback-state';
  location.href = 'https://accounts.spotify.com/authorize?response_type=code&client_id=' + encodeURIComponent(CID)
    + '&scope=' + encodeURIComponent(scope) + '&redirect_uri=' + encodeURIComponent(REDIRECT)
    + '&code_challenge_method=S256&code_challenge=' + challenge;
}
async function refreshAccess(){
  if (!rt) return false;
  const r = await fetch('https://accounts.spotify.com/api/token', {
    method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body: new URLSearchParams({grant_type:'refresh_token', refresh_token: rt, client_id: CID})
  });
  if (!r.ok) return false;
  const j = await r.json();
  if (j.access_token){
    token = j.access_token; localStorage.setItem('vr_at', token);
    if (j.refresh_token){
      rt = j.refresh_token; localStorage.setItem('vr_rt', rt);
      fetch('/api/token', {method:'POST', body: rt}).catch(()=>{});
    }
    return true;
  }
  return false;
}
async function boot(){
  const qp = new URLSearchParams(location.search);
  if (qp.get('code')){
    const verifier = localStorage.getItem('vr_ver') || '';
    const r = await fetch('https://accounts.spotify.com/api/token', {
      method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
      body: new URLSearchParams({grant_type:'authorization_code', code: qp.get('code'), redirect_uri: REDIRECT, client_id: CID, code_verifier: verifier})
    });
    const j = await r.json();
    if (j.access_token){
      token = j.access_token; localStorage.setItem('vr_at', token);
      if (j.refresh_token){
        rt = j.refresh_token; localStorage.setItem('vr_rt', rt);
        await fetch('/api/token', {method:'POST', body: rt}).catch(()=>{});
      }
      history.replaceState({}, '', '/player');
    }
  }
  if (!token && rt) await refreshAccess();
  if (!token){
    st.textContent = 'Clique abaixo para autorizar sua conta Spotify Premium:';
    document.getElementById('btnBox').style.display = 'block';
    fetch('/api/nowplaying', {method:'POST', body:'Faca login no navegador (Spotify Premium)'}).catch(()=>{});
    return;
  }
  initSdk();
}
window.onSpotifyWebPlaybackSDKReady = () => { if (token && !player) initSdk(); };
function initSdk(){
  if (!window.Spotify || !token || player) return;
  st.textContent = 'Conectando player Web Playback SDK...';
  player = new Spotify.Player({
    name: 'GTA VI - Vice Tops',
    getOAuthToken: async cb => { if (!token) await refreshAccess(); cb(token); },
    volume: 0.8
  });
  player.addListener('ready', async ({device_id}) => {
    devId = device_id; st.textContent = 'Conectado ao GTA VI (Vice Tops)';
    if (!transferred){
      transferred = true;
      await fetch('https://api.spotify.com/v1/me/player/play?device_id=' + devId, {
        method:'PUT', headers:{'Authorization':'Bearer ' + token, 'Content-Type':'application/json'},
        body: JSON.stringify({context_uri: PL})
      }).catch(()=>{});
    }
  });
  player.addListener('authentication_error', async () => {
    if (await refreshAccess()) location.reload();
    else { localStorage.removeItem('vr_at'); st.textContent='Login expirado.'; document.getElementById('btnBox').style.display='block'; }
  });
  player.addListener('player_state_changed', s => {
    if (!s || !s.track_window || !s.track_window.current_track) return;
    const t = s.track_window.current_track;
    const artists = (t.artists || []).map(a=>a.name).join(', ');
    const label = artists ? (artists + ' - ' + t.name) : t.name;
    st.textContent = label;
    fetch('/api/nowplaying', {method:'POST', body: label}).catch(()=>{});
  });
  player.connect();
  let lastShouldPlay = null;
  let lastVol = -1;
  setInterval(async () => {
    try{
      const r = await fetch('/api/state'); const g = await r.json();
      if (player){
        const shouldPlay = Boolean(g.active && !g.paused);
        const v = shouldPlay ? Math.max(0, Math.min(1, g.gain)) : 0;
        if (Math.abs(v - lastVol) > 0.015){
          lastVol = v;
          await player.setVolume(v);
        }
        if (shouldPlay !== lastShouldPlay){
          lastShouldPlay = shouldPlay;
          if (!shouldPlay) player.pause().catch(()=>{});
          else player.resume().catch(()=>{});
        }
        if (g.cmdSeq !== lastSeq){
          lastSeq = g.cmdSeq;
          if (g.cmd === 'next') player.nextTrack().catch(()=>{});
          else if (g.cmd === 'prev') player.previousTrack().catch(()=>{});
        }
      }
    }catch(_){}
  }, 90);
}
boot();
</script></body></html>
)JS";
        return html;
    }

    static std::string readHttpRequest(SOCKET s) {
        std::string req;
        char buf[2048];
        for (int tries = 0; tries < 8; ++tries) {
            int n = recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.append(buf, n);
            size_t hdrEnd = req.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) {
                size_t clPos = req.find("Content-Length:");
                if (clPos == std::string::npos) clPos = req.find("content-length:");
                size_t contentLen = 0;
                if (clPos != std::string::npos && clPos < hdrEnd) {
                    contentLen = static_cast<size_t>(std::atoi(req.c_str() + clPos + 15));
                }
                if (req.size() >= hdrEnd + 4 + contentLen) break;
            }
        }
        return req;
    }

    static void sendHttp(SOCKET s, const char* status, const char* ctype, const std::string& body) {
        std::string hdr = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + ctype +
                          "\r\nAccess-Control-Allow-Origin: *\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
        send(s, hdr.data(), static_cast<int>(hdr.size()), 0);
        if (!body.empty()) send(s, body.data(), static_cast<int>(body.size()), 0);
    }

    void httpServerLoop() {
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

        SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (srv == INVALID_SOCKET) {
            WSACleanup();
            return;
        }
        int opt = 1;
        setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

        int port = 27654;
        {
            std::lock_guard<std::mutex> lk(cfgMtx_);
            port = port_;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<u_short>(port));

        if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
            listen(srv, 8) == SOCKET_ERROR) {
            closesocket(srv);
            WSACleanup();
            return;
        }

        while (running_.load()) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(srv, &fds);
            timeval tv{0, 120000};  // 120ms poll
            int r = select(0, &fds, nullptr, nullptr, &tv);
            if (r <= 0) continue;

            SOCKET cli = accept(srv, nullptr, nullptr);
            if (cli == INVALID_SOCKET) continue;
            DWORD rcvTimeout = 1500;
            setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

            std::string req = readHttpRequest(cli);
            if (!req.empty()) {
                size_t sp1 = req.find(' ');
                size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : req.find(' ', sp1 + 1);
                std::string method = (sp1 != std::string::npos) ? req.substr(0, sp1) : "";
                std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                                       ? req.substr(sp1 + 1, sp2 - sp1 - 1)
                                       : "/";
                size_t hdrEnd = req.find("\r\n\r\n");
                std::string body = (hdrEnd != std::string::npos) ? req.substr(hdrEnd + 4) : "";

                if (path.rfind("/player", 0) == 0 || path.rfind("/callback", 0) == 0) {
                    sendHttp(cli, "200 OK", "text/html; charset=utf-8", buildPlayerHtml());
                } else if (path == "/api/state") {
                    std::string cmdCopy;
                    {
                        std::lock_guard<std::mutex> lk(cmdStrMtx_);
                        cmdCopy = pendingSdkCmd_;
                    }
                    char json[256]{};
                    std::snprintf(json, sizeof(json),
                                  "{\"active\":%s,\"paused\":%s,\"gain\":%.3f,\"cmdSeq\":%llu,\"cmd\":\"%s\"}",
                                  wantActive_.load() ? "true" : "false",
                                  wantPaused_.load() ? "true" : "false",
                                  gain_.load(std::memory_order_relaxed),
                                  static_cast<unsigned long long>(sdkCmdSeq_.load()),
                                  cmdCopy.c_str());
                    sendHttp(cli, "200 OK", "application/json", json);
                } else if (method == "POST" && path == "/api/nowplaying") {
                    std::string clean = trimUtf8(body);
                    if (!clean.empty()) setLabel(clean);
                    sendHttp(cli, "200 OK", "text/plain", "ok");
                } else if (method == "POST" && path == "/api/token") {
                    std::string tok = trimUtf8(body);
                    TokenSaveCallback cb;
                    if (!tok.empty()) {
                        std::lock_guard<std::mutex> lk(cfgMtx_);
                        refreshToken_ = tok;
                        cb = tokenSaveCb_;
                    }
                    if (cb) cb(tok);
                    sendHttp(cli, "200 OK", "text/plain", "ok");
                } else {
                    sendHttp(cli, "404 Not Found", "text/plain", "not found");
                }
            }
            closesocket(cli);
        }

        closesocket(srv);
        WSACleanup();
    }

    void workerLoop() {
        HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        if (usingPremiumSdk()) {
            httpThread_ = std::thread(&SpotifyDirectStation::httpServerLoop, this);
        }

        while (running_.load()) {
            if (launchEdgeRequested_.exchange(false) && usingPremiumSdk()) {
                launchEdgeIfNeeded();
            }

            if (usingPremiumSdk()) {
                ULONGLONG now = GetTickCount64();
                if (now - lastWasapiUpdateMs_ >= 100 && edgePid_ != 0) {
                    lastWasapiUpdateMs_ = now;
                    applyWasapiBalanceToEdge(pan_.load(std::memory_order_relaxed));
                }
                std::unique_lock<std::mutex> lk(freeMtx_);
                cv_.wait_for(lk, std::chrono::milliseconds(80));
                continue;
            }

            FreeCmd cmd{};
            bool hasCmd = false;
            {
                std::unique_lock<std::mutex> lk(freeMtx_);
                if (freeQueue_.empty()) {
                    cv_.wait_for(lk, std::chrono::milliseconds(150));
                }
                if (!freeQueue_.empty()) {
                    cmd = freeQueue_.front();
                    freeQueue_.pop();
                    hasCmd = true;
                }
            }
            if (!hasCmd) continue;

            if (cmd == FreeCmd::PREFETCH_ONLY) {
                ensureFreePlaylistLoaded();
            } else if (cmd == FreeCmd::FETCH_PLAYLIST) {
                {
                    std::lock_guard<std::mutex> lk(freeTracksMtx_);
                    freeTracks_.clear();
                    freeOrder_.clear();
                    freePos_ = 0;
                }
                ensureFreePlaylistLoaded();
                if (wantActive_.load()) playFreeAtCurrent();
            } else if (cmd == FreeCmd::PLAY) {
                playFreeAtCurrent();
            } else if (cmd == FreeCmd::PLAY_INDEX) {
                int target = requestedTrackIdx_.exchange(-1);
                if (target >= 0) {
                    std::lock_guard<std::mutex> lk(freeTracksMtx_);
                    for (size_t i = 0; i < freeOrder_.size(); ++i) {
                        if (freeOrder_[i] == static_cast<size_t>(target)) {
                            freePos_ = i;
                            break;
                        }
                    }
                }
                playFreeAtCurrent();
            } else if (cmd == FreeCmd::NEXT) {
                {
                    std::lock_guard<std::mutex> lk(freeTracksMtx_);
                    if (!freeOrder_.empty()) freePos_ = (freePos_ + 1) % freeOrder_.size();
                }
                playFreeAtCurrent();
            } else if (cmd == FreeCmd::PREV) {
                {
                    std::lock_guard<std::mutex> lk(freeTracksMtx_);
                    if (!freeOrder_.empty()) freePos_ = (freePos_ + freeOrder_.size() - 1) % freeOrder_.size();
                }
                playFreeAtCurrent();
            }
        }

        if (!lastTempFile_.empty()) {
            DeleteFileW(lastTempFile_.c_str());
            lastTempFile_.clear();
        }
        if (SUCCEEDED(comHr)) CoUninitialize();
    }
};

#endif  // VICERADIO_NO_MF

}  // namespace vice_radio
