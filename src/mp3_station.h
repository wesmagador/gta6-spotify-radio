#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace vice_radio {

inline std::string wideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int bytes = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), &out[0], bytes, nullptr, nullptr);
    return out;
}

inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int chars = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (chars <= 0) return {};
    std::wstring out(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], chars);
    return out;
}

inline std::string trimUtf8(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (static_cast<unsigned char>(s[a]) <= 32)) ++a;
    size_t b = s.size();
    while (b > a && (static_cast<unsigned char>(s[b - 1]) <= 32)) --b;
    return s.substr(a, b - a);
}

inline bool isStrictMp3Filename(const std::wstring& name) {
    if (name.size() <= 4) return false;
    size_t n = name.size();
    return name[n - 4] == L'.' &&
           std::towlower(name[n - 3]) == L'm' &&
           std::towlower(name[n - 2]) == L'p' &&
           name[n - 1] == L'3';
}

inline std::string latin1ToUtf8(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = data[i];
        if (c == 0) break;
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return trimUtf8(out);
}

inline std::string utf16BytesToUtf8(const uint8_t* data, size_t len, bool defaultBigEndian) {
    if (len < 2) return {};
    size_t off = 0;
    bool bigEndian = defaultBigEndian;
    if (data[0] == 0xFF && data[1] == 0xFE) {
        bigEndian = false;
        off = 2;
    } else if (data[0] == 0xFE && data[1] == 0xFF) {
        bigEndian = true;
        off = 2;
    }
    std::wstring ws;
    ws.reserve((len - off) / 2);
    for (size_t i = off; i + 1 < len; i += 2) {
        wchar_t ch = bigEndian
                         ? static_cast<wchar_t>((static_cast<uint16_t>(data[i]) << 8) | data[i + 1])
                         : static_cast<wchar_t>(static_cast<uint16_t>(data[i]) | (static_cast<uint16_t>(data[i + 1]) << 8));
        if (ch == 0) break;
        ws.push_back(ch);
    }
    return trimUtf8(wideToUtf8(ws));
}

inline std::string decodeId3Text(const uint8_t* data, size_t len) {
    if (!data || len == 0) return {};
    uint8_t enc = data[0];
    const uint8_t* p = data + 1;
    size_t n = len - 1;
    if (n == 0) return {};

    if (enc == 0) {
        return latin1ToUtf8(p, n);
    }
    if (enc == 1) {
        return utf16BytesToUtf8(p, n, false);
    }
    if (enc == 2) {
        return utf16BytesToUtf8(p, n, true);
    }
    if (enc == 3) {
        size_t actual = 0;
        while (actual < n && p[actual] != 0) ++actual;
        return trimUtf8(std::string(reinterpret_cast<const char*>(p), actual));
    }
    return {};
}

inline void parseMp3Metadata(const std::wstring& path, std::string& outArtist, std::string& outTitle) {
    outArtist.clear();
    outTitle.clear();

    FILE* f = _wfopen(path.c_str(), L"rb");
    if (f) {
        uint8_t hdr[10]{};
        if (std::fread(hdr, 1, 10, f) == 10 && hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
            uint8_t verMajor = hdr[3];
            uint32_t tagSize =
                (static_cast<uint32_t>(hdr[6] & 0x7F) << 21) |
                (static_cast<uint32_t>(hdr[7] & 0x7F) << 14) |
                (static_cast<uint32_t>(hdr[8] & 0x7F) << 7) |
                static_cast<uint32_t>(hdr[9] & 0x7F);
            if (tagSize > 0 && tagSize <= 2 * 1024 * 1024) {
                std::vector<uint8_t> buf(tagSize);
                size_t got = std::fread(buf.data(), 1, tagSize, f);
                size_t pos = 0;
                if ((hdr[5] & 0x40) != 0 && got >= 4) {
                    uint32_t ext = (verMajor >= 4)
                                       ? ((uint32_t(buf[0] & 0x7F) << 21) | (uint32_t(buf[1] & 0x7F) << 14) |
                                          (uint32_t(buf[2] & 0x7F) << 7) | uint32_t(buf[3] & 0x7F))
                                       : ((uint32_t(buf[0]) << 24) | (uint32_t(buf[1]) << 16) |
                                          (uint32_t(buf[2]) << 8) | uint32_t(buf[3]) + 4);
                    pos = std::min<size_t>(ext, got);
                }
                while (verMajor >= 3 && pos + 10 <= got) {
                    if (buf[pos] == 0) break;
                    char fid[5]{
                        static_cast<char>(buf[pos]),
                        static_cast<char>(buf[pos + 1]),
                        static_cast<char>(buf[pos + 2]),
                        static_cast<char>(buf[pos + 3]),
                        '\0'};
                    uint32_t fsz = (verMajor >= 4)
                                       ? ((uint32_t(buf[pos + 4] & 0x7F) << 21) | (uint32_t(buf[pos + 5] & 0x7F) << 14) |
                                          (uint32_t(buf[pos + 6] & 0x7F) << 7) | uint32_t(buf[pos + 7] & 0x7F))
                                       : ((uint32_t(buf[pos + 4]) << 24) | (uint32_t(buf[pos + 5]) << 16) |
                                          (uint32_t(buf[pos + 6]) << 8) | uint32_t(buf[pos + 7]));
                    pos += 10;
                    if (fsz == 0 || pos + fsz > got) break;
                    if (std::strcmp(fid, "TIT2") == 0 && outTitle.empty()) {
                        outTitle = decodeId3Text(&buf[pos], fsz);
                    } else if (std::strcmp(fid, "TPE1") == 0 && outArtist.empty()) {
                        outArtist = decodeId3Text(&buf[pos], fsz);
                    }
                    pos += fsz;
                }
            }
        }

        if (outTitle.empty() || outArtist.empty()) {
            if (_fseeki64(f, -128, SEEK_END) == 0) {
                uint8_t v1[128]{};
                if (std::fread(v1, 1, 128, f) == 128 && v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
                    if (outTitle.empty()) outTitle = latin1ToUtf8(v1 + 3, 30);
                    if (outArtist.empty()) outArtist = latin1ToUtf8(v1 + 33, 30);
                }
            }
        }
        std::fclose(f);
    }

    if (outTitle.empty()) {
        size_t slash = path.find_last_of(L"\\/");
        std::wstring fname = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
        if (fname.size() > 4) fname.resize(fname.size() - 4);
        std::string stem = trimUtf8(wideToUtf8(fname));
        size_t dash = stem.find(" - ");
        if (dash != std::string::npos && outArtist.empty()) {
            outArtist = trimUtf8(stem.substr(0, dash));
            outTitle = trimUtf8(stem.substr(dash + 3));
        } else {
            outTitle = stem;
        }
    }
}

struct Mp3Track {
    std::wstring path;
    std::string artist;
    std::string title;
    std::string displayLabel;
};

class Mp3Station {
public:
    ~Mp3Station() { shutdown(); }

    void start(const std::wstring& musicsDir) {
        if (running_.load()) return;
        dir_ = musicsDir;
        scanFolder(dir_);
        running_.store(true);
        worker_ = std::thread(&Mp3Station::workerLoop, this);
    }

    void shutdown() {
        if (!running_.exchange(false)) return;
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            cmds_.push({CmdType::STOP_AND_CLOSE, 0});
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    size_t scanFolder(const std::wstring& dir) {
        dir_ = dir;
        if (!dir_.empty()) {
            CreateDirectoryW(dir_.c_str(), nullptr);
        }

        std::wstring pattern = dir_;
        if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') {
            pattern.push_back(L'\\');
        }
        std::wstring base = pattern;
        pattern += L"*";

        std::vector<Mp3Track> found;
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring fname(fd.cFileName);
                if (!isStrictMp3Filename(fname)) continue;

                Mp3Track t{};
                t.path = base + fname;
                parseMp3Metadata(t.path, t.artist, t.title);
                if (!t.artist.empty() && !t.title.empty()) {
                    t.displayLabel = t.artist + " - " + t.title;
                } else {
                    t.displayLabel = t.title.empty() ? wideToUtf8(fname) : t.title;
                }
                found.push_back(std::move(t));
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }

        std::sort(found.begin(), found.end(), [](const Mp3Track& a, const Mp3Track& b) {
            return _wcsicmp(a.path.c_str(), b.path.c_str()) < 0;
        });

        std::lock_guard<std::mutex> lk(dataMtx_);
        tracks_.swap(found);
        rebuildOrderLocked();
        if (tracks_.empty()) {
            curTrackLabel_ = "Pasta mods\\musics vazia (.mp3)";
        } else if (curOrderPos_ >= order_.size()) {
            curOrderPos_ = 0;
            updateLabelLocked();
        } else {
            updateLabelLocked();
        }
        return tracks_.size();
    }

    void play() { enqueue(CmdType::PLAY, 0); }
    void pause() { enqueue(CmdType::PAUSE, 0); }
    void togglePlayPause() { enqueue(CmdType::TOGGLE, 0); }
    void next() { enqueue(CmdType::NEXT, 0); }
    void prev() { enqueue(CmdType::PREV, 0); }
    void setVolume(int vol0to100) { enqueue(CmdType::VOLUME, std::clamp(vol0to100, 0, 100)); }
    void setShuffle(bool shuf) { enqueue(CmdType::SHUFFLE, shuf ? 1 : 0); }

    void rescan() {
        scanFolder(dir_);
        enqueue(CmdType::RESCAN_REFRESH, 0);
    }

    size_t trackCount() const {
        std::lock_guard<std::mutex> lk(dataMtx_);
        return tracks_.size();
    }

    std::string currentTrackLabel() const {
        std::lock_guard<std::mutex> lk(dataMtx_);
        return curTrackLabel_;
    }

    bool isPlaying() const { return playing_.load(); }
    float progress01() const { return progress_.load(); }
    uint64_t trackChangeSeq() const { return trackChangeSeq_.load(); }

private:
    enum class CmdType { PLAY, PAUSE, TOGGLE, NEXT, PREV, VOLUME, SHUFFLE, RESCAN_REFRESH, STOP_AND_CLOSE };
    struct Cmd {
        CmdType type;
        int arg;
    };

    using PfnMciSendStringW = DWORD(WINAPI*)(LPCWSTR, LPWSTR, UINT, HANDLE);

    std::wstring dir_;
    mutable std::mutex dataMtx_;
    std::vector<Mp3Track> tracks_;
    std::vector<size_t> order_;
    size_t curOrderPos_ = 0;
    std::string curTrackLabel_ = "Pasta mods\\musics vazia (.mp3)";

    std::atomic<bool> running_{false};
    std::atomic<bool> playing_{false};
    std::atomic<int> volume_{75};
    std::atomic<bool> shuffle_{true};
    std::atomic<float> progress_{0.0f};
    std::atomic<uint64_t> trackChangeSeq_{0};

    std::mutex cmdMtx_;
    std::condition_variable cv_;
    std::queue<Cmd> cmds_;
    std::thread worker_;

    bool aliasOpen_ = false;
    std::wstring openedPath_;
    ULONGLONG openedAtMs_ = 0;
    PfnMciSendStringW mciSend_ = nullptr;
    HMODULE winmm_ = nullptr;

    void enqueue(CmdType t, int arg) {
        if (!running_.load()) {
            if (t == CmdType::VOLUME) volume_.store(arg);
            if (t == CmdType::SHUFFLE) shuffle_.store(arg != 0);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            cmds_.push({t, arg});
        }
        cv_.notify_one();
    }

    void rebuildOrderLocked() {
        order_.resize(tracks_.size());
        for (size_t i = 0; i < tracks_.size(); ++i) order_[i] = i;
        if (shuffle_.load() && order_.size() > 1) {
            std::mt19937 rng(static_cast<uint32_t>(GetTickCount64()));
            std::shuffle(order_.begin(), order_.end(), rng);
        }
        curOrderPos_ = 0;
    }

    void updateLabelLocked() {
        if (tracks_.empty() || order_.empty()) {
            curTrackLabel_ = "Pasta mods\\musics vazia (.mp3)";
        } else {
            size_t idx = order_[curOrderPos_ % order_.size()];
            curTrackLabel_ = tracks_[idx].displayLabel;
        }
    }

    DWORD mci(const std::wstring& cmd, std::wstring* out = nullptr) {
        if (!mciSend_) return 1;
        wchar_t buf[256]{};
        DWORD rc = mciSend_(cmd.c_str(), buf, out ? 255 : 0, nullptr);
        if (out && rc == 0) *out = buf;
        return rc;
    }

    void closeAlias() {
        if (aliasOpen_) {
            mci(L"stop vice_classics_mp3");
            mci(L"close vice_classics_mp3");
            aliasOpen_ = false;
            openedPath_.clear();
            progress_.store(0.0f);
        }
    }

    void applyVolumeMci() {
        if (!aliasOpen_) return;
        int v = std::clamp(volume_.load(), 0, 100) * 10;  // MCI 0..1000
        wchar_t cmd[96]{};
        std::swprintf(cmd, 96, L"setaudio vice_classics_mp3 volume to %d", v);
        mci(cmd);
    }

    bool openCurrentAndPlay(bool startPlaying) {
        Mp3Track tr{};
        {
            std::lock_guard<std::mutex> lk(dataMtx_);
            if (tracks_.empty() || order_.empty()) {
                closeAlias();
                playing_.store(false);
                curTrackLabel_ = "Pasta mods\\musics vazia (.mp3)";
                return false;
            }
            size_t idx = order_[curOrderPos_ % order_.size()];
            tr = tracks_[idx];
            curTrackLabel_ = tr.displayLabel;
        }

        closeAlias();
        std::wstring openCmd = L"open \"" + tr.path + L"\" type mpegvideo alias vice_classics_mp3";
        if (mci(openCmd) != 0) {
            // Fallback without type specifier
            openCmd = L"open \"" + tr.path + L"\" alias vice_classics_mp3";
            if (mci(openCmd) != 0) {
                playing_.store(false);
                return false;
            }
        }
        aliasOpen_ = true;
        openedPath_ = tr.path;
        openedAtMs_ = GetTickCount64();
        mci(L"set vice_classics_mp3 time format milliseconds");
        applyVolumeMci();

        if (startPlaying) {
            if (mci(L"play vice_classics_mp3") == 0) {
                playing_.store(true);
                trackChangeSeq_.fetch_add(1);
                return true;
            }
        }
        playing_.store(false);
        return false;
    }

    void stepTrack(int delta) {
        size_t n = 0;
        {
            std::lock_guard<std::mutex> lk(dataMtx_);
            n = order_.size();
            if (n > 0) {
                if (delta >= 0) {
                    curOrderPos_ = (curOrderPos_ + 1) % n;
                } else {
                    curOrderPos_ = (curOrderPos_ + n - 1) % n;
                }
                updateLabelLocked();
            }
        }
        if (n > 0) {
            openCurrentAndPlay(true);
        }
    }

    void workerLoop() {
        winmm_ = LoadLibraryW(L"winmm.dll");
        if (winmm_) {
            mciSend_ = reinterpret_cast<PfnMciSendStringW>(GetProcAddress(winmm_, "mciSendStringW"));
        }

        while (running_.load()) {
            Cmd cmd{CmdType::PLAY, 0};
            bool hasCmd = false;
            {
                std::unique_lock<std::mutex> lk(cmdMtx_);
                if (cmds_.empty()) {
                    cv_.wait_for(lk, std::chrono::milliseconds(220));
                }
                if (!cmds_.empty()) {
                    cmd = cmds_.front();
                    cmds_.pop();
                    hasCmd = true;
                }
            }

            if (hasCmd) {
                switch (cmd.type) {
                    case CmdType::STOP_AND_CLOSE:
                        closeAlias();
                        playing_.store(false);
                        break;
                    case CmdType::PLAY:
                        if (!aliasOpen_) {
                            openCurrentAndPlay(true);
                        } else if (!playing_.load()) {
                            applyVolumeMci();
                            if (mci(L"resume vice_classics_mp3") != 0) {
                                mci(L"play vice_classics_mp3");
                            }
                            playing_.store(true);
                        }
                        break;
                    case CmdType::PAUSE:
                        if (aliasOpen_ && playing_.load()) {
                            mci(L"pause vice_classics_mp3");
                        }
                        playing_.store(false);
                        break;
                    case CmdType::TOGGLE:
                        if (playing_.load()) {
                            if (aliasOpen_) mci(L"pause vice_classics_mp3");
                            playing_.store(false);
                        } else {
                            if (!aliasOpen_) {
                                openCurrentAndPlay(true);
                            } else {
                                applyVolumeMci();
                                if (mci(L"resume vice_classics_mp3") != 0) {
                                    mci(L"play vice_classics_mp3");
                                }
                                playing_.store(true);
                            }
                        }
                        break;
                    case CmdType::NEXT:
                        stepTrack(1);
                        break;
                    case CmdType::PREV:
                        stepTrack(-1);
                        break;
                    case CmdType::VOLUME:
                        volume_.store(cmd.arg);
                        applyVolumeMci();
                        break;
                    case CmdType::SHUFFLE: {
                        shuffle_.store(cmd.arg != 0);
                        std::lock_guard<std::mutex> lk(dataMtx_);
                        rebuildOrderLocked();
                        updateLabelLocked();
                        break;
                    }
                    case CmdType::RESCAN_REFRESH:
                        if (playing_.load()) openCurrentAndPlay(true);
                        break;
                }
                continue;
            }

            // Periodic playback status & auto-advance polling
            if (aliasOpen_ && playing_.load()) {
                std::wstring modeStr;
                if (mci(L"status vice_classics_mp3 mode", &modeStr) == 0) {
                    if (modeStr == L"stopped" && (GetTickCount64() - openedAtMs_ > 400)) {
                        stepTrack(1);
                        continue;
                    }
                }
                std::wstring posStr, lenStr;
                if (mci(L"status vice_classics_mp3 position", &posStr) == 0 &&
                    mci(L"status vice_classics_mp3 length", &lenStr) == 0) {
                    double p = _wtof(posStr.c_str());
                    double l = _wtof(lenStr.c_str());
                    if (l > 1.0) {
                        progress_.store(static_cast<float>(std::clamp(p / l, 0.0, 1.0)));
                    }
                }
            }
        }

        closeAlias();
        if (winmm_) {
            FreeLibrary(winmm_);
            winmm_ = nullptr;
            mciSend_ = nullptr;
        }
    }
};

}  // namespace vice_radio
