#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../sdk/inc/main.h"
#include "../sdk/inc/types.h"
#include "../sdk/inc/natives.h"

#include "spatial_audio.h"
#include "mp3_station.h"
#include "spotify_direct.h"

namespace {

constexpr int kMaxUiTracks = 20;

enum AppTab : int {
    TAB_MP3 = 0,
    TAB_SPOTIFY = 1,
    TAB_COUNT = 2,
};

enum ActiveSource : int {
    SOURCE_NONE = 0,
    SOURCE_MP3 = 1,
    SOURCE_SPOTIFY = 2,
};

struct RadioConfig {
    int activeTab = TAB_MP3;
    int volume = 80;
    bool shuffle = false;
    bool showNowPlaying = true;

    vice_radio::SpotifyMode spotifyMode = vice_radio::SpotifyMode::Premium;
    std::string spotifyPlaylist = "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M";
    std::string spotifyClientId;
    int spotifyPort = 27654;
    std::string spotifyRefreshToken;
};

struct DbState {
    bool ready = false;
    Hash root = 0;
    Hash screenMode = 0;
    Hash focusIdx = 0;
    Hash tab = 0;
    Hash playState = 0;
    Hash shuffle = 0;
    Hash volStep = 0;
    Hash volFloat = 0;
    Hash isEmpty = 0;
    Hash mp3Count = 0;
    Hash mp3PlayingIdx = 0;
    Hash spCount = 0;
    Hash spPlayingIdx = 0;

    int lastScreenMode = -1;
    int lastFocusIdx = -1;
    int lastTab = -1;
    int lastPlayState = -1;
    int lastShuffle = -1;
    int lastVolStep = -1;
    float lastVolFloat = -1.0f;
    int lastIsEmpty = -1;
    int lastMp3Count = -1;
    int lastMp3PlayingIdx = -99;
    int lastSpCount = -1;
    int lastSpPlayingIdx = -99;
};

HMODULE g_module = nullptr;
std::string g_baseDir;
std::string g_iniPath;
std::wstring g_musicsDir;
RadioConfig g_cfg{};
DbState g_db{};

vice_radio::Mp3Station g_mp3;
vice_radio::SpotifyDirectStation g_spotify;

std::atomic<bool> g_running{false};
std::atomic<bool> g_phoneAppOpen{false};
std::atomic<int> g_tab{TAB_MP3};
std::atomic<int> g_source{SOURCE_NONE};
std::atomic<int> g_volume{80};
std::atomic<bool> g_shuffle{false};

inline Hash addDataFloatByHash(int parent, Hash name, float val) {
    return vh::invoke<Hash>(0xC3856A76111FE6C8ull, parent, name, val);
}

std::string getIniString(const char* section, const char* key, const char* defVal, const char* path) {
    char buf[512]{};
    GetPrivateProfileStringA(section, key, defVal, buf, sizeof(buf), path);
    return vice_radio::trimUtf8(buf);
}

void writeIniDefaultsIfMissing() {
    if (g_iniPath.empty()) return;
    if (GetPrivateProfileIntA("vice_radio", "active_tab", -1, g_iniPath.c_str()) < 0) {
        WritePrivateProfileStringA("vice_radio", "active_tab", "0", g_iniPath.c_str());
        if (GetPrivateProfileIntA("vice_radio", "volume", -1, g_iniPath.c_str()) < 0) {
            WritePrivateProfileStringA("vice_radio", "volume", "80", g_iniPath.c_str());
        }
        WritePrivateProfileStringA("vice_radio", "shuffle", "0", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "show_now_playing", "1", g_iniPath.c_str());
    }
    if (getIniString("spotify", "spotify_mode", "", g_iniPath.c_str()).empty()) {
        WritePrivateProfileStringA("spotify", "spotify_mode", "premium", g_iniPath.c_str());
        WritePrivateProfileStringA("spotify", "spotify_playlist",
                                   "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M", g_iniPath.c_str());
        WritePrivateProfileStringA("spotify", "spotify_client_id", "", g_iniPath.c_str());
        WritePrivateProfileStringA("spotify", "spotify_port", "27654", g_iniPath.c_str());
        WritePrivateProfileStringA("spotify", "spotify_refresh_token", "", g_iniPath.c_str());
    }
}

void resolvePaths(HMODULE mod) {
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(mod, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::string p(buf, n);
        size_t s = p.find_last_of("\\/");
        g_baseDir = (s == std::string::npos) ? "" : p.substr(0, s + 1);
    }
    g_iniPath = g_baseDir + "ViceRadio.ini";

    wchar_t wbuf[MAX_PATH]{};
    DWORD wn = GetModuleFileNameW(mod, wbuf, MAX_PATH);
    if (wn > 0 && wn < MAX_PATH) {
        std::wstring wp(wbuf, wn);
        size_t s = wp.find_last_of(L"\\/");
        std::wstring wdir = (s == std::wstring::npos) ? L"" : wp.substr(0, s + 1);
        g_musicsDir = wdir + L"musics";
    } else {
        g_musicsDir = L"musics";
    }
}

void loadConfig() {
    if (g_iniPath.empty()) return;
    writeIniDefaultsIfMissing();

    int tab = GetPrivateProfileIntA("vice_radio", "active_tab", TAB_MP3, g_iniPath.c_str());
    g_cfg.activeTab = std::clamp(tab, 0, TAB_COUNT - 1);

    int vol = GetPrivateProfileIntA("vice_radio", "volume", 80, g_iniPath.c_str());
    g_cfg.volume = std::clamp(vol, 0, 100);

    g_cfg.shuffle = GetPrivateProfileIntA("vice_radio", "shuffle", 0, g_iniPath.c_str()) != 0;
    g_cfg.showNowPlaying = GetPrivateProfileIntA("vice_radio", "show_now_playing", 1, g_iniPath.c_str()) != 0;

    std::string modeStr = getIniString("spotify", "spotify_mode", "premium", g_iniPath.c_str());
    g_cfg.spotifyMode = vice_radio::parseSpotifyMode(modeStr);
    g_cfg.spotifyPlaylist = getIniString("spotify", "spotify_playlist",
                                         "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M", g_iniPath.c_str());
    g_cfg.spotifyClientId = getIniString("spotify", "spotify_client_id", "", g_iniPath.c_str());
    g_cfg.spotifyPort = GetPrivateProfileIntA("spotify", "spotify_port", 27654, g_iniPath.c_str());
    g_cfg.spotifyRefreshToken = getIniString("spotify", "spotify_refresh_token", "", g_iniPath.c_str());

    g_tab.store(g_cfg.activeTab);
    g_volume.store(g_cfg.volume);
    g_shuffle.store(g_cfg.shuffle);
}

void saveConfig() {
    if (g_iniPath.empty()) return;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_tab.load());
    WritePrivateProfileStringA("vice_radio", "active_tab", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", g_volume.load());
    WritePrivateProfileStringA("vice_radio", "volume", buf, g_iniPath.c_str());

    WritePrivateProfileStringA("vice_radio", "shuffle", g_shuffle.load() ? "1" : "0", g_iniPath.c_str());
}

std::string activeTrackDisplay() {
    int src = g_source.load();
    if (src == SOURCE_MP3) return g_mp3.currentTrackLabel();
    if (src == SOURCE_SPOTIFY) return g_spotify.currentTrackLabel();
    return {};
}

void notifyNowPlaying() {
    if (!g_cfg.showNowPlaying) return;
    std::string track = vice_radio::truncateUtf8Ellipsis(activeTrackDisplay(), 44);
    if (!track.empty()) {
        std::string msg = "Vice Music: " + track;
        showNotification(msg.c_str());
    }
}

void initDatabinding() {
    static bool attempted = false;
    if (g_db.ready || attempted) return;
    attempted = true;

    if (!nativeExists(0x8717141B28246B54ull) || !nativeExists(0x0BCAF521D9806AD8ull) ||
        !nativeExists(0xC8994726CCA3C094ull) || !nativeExists(0x14EA256C20AFB413ull)) {
        logLine("Vice Music: DATABINDING natives indisponiveis nesta build.");
        return;
    }

    g_db.root = DATABINDING::_DATABINDING_ADD_DATA_CONTAINER_FROM_PATH_BY_HASH(
        static_cast<Any>(0), static_cast<Hash>(vice_radio::joaat("ViceMusic")));
    if (g_db.root == 0 && nativeExists(0xA4497DA86744EBCBull)) {
        g_db.root = DATABINDING::_DATABINDING_ADD_DATA_CONTAINER_BY_HASH(
            0, static_cast<Hash>(vice_radio::joaat("ViceMusic")));
    }
    if (g_db.root == 0) {
        logLine("Vice Music: falha ao criar container DATABINDING ViceMusic.");
        return;
    }

    int rootInt = static_cast<int>(g_db.root);
    g_db.screenMode = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_screenMode")), 0);
    g_db.focusIdx = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_focusIdx")), 0);
    g_db.tab = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_tab")), g_tab.load());
    g_db.playState = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_playState")), 0);
    g_db.shuffle = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_shuffle")), g_shuffle.load() ? 1 : 0);

    int volStepInit = std::clamp((g_volume.load() + 5) / 10, 0, 10);
    float volFloatInit = static_cast<float>(g_volume.load()) / 100.0f;
    g_db.volStep = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_volStep")), volStepInit);
    g_db.volFloat = addDataFloatByHash(
        rootInt, static_cast<Hash>(vice_radio::joaat("_volFloat")), volFloatInit);

    int mp3CountInit = std::min(kMaxUiTracks, static_cast<int>(g_mp3.trackCount()));
    int spCountInit = std::min(kMaxUiTracks, static_cast<int>(g_spotify.getTrackLabels().size()));
    int isEmptyInit = ((g_tab.load() == TAB_MP3 ? mp3CountInit : spCountInit) == 0) ? 1 : 0;

    g_db.isEmpty = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_isEmpty")), isEmptyInit);
    g_db.mp3Count = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_mp3Count")), mp3CountInit);
    g_db.mp3PlayingIdx = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_mp3PlayingIdx")), -1);
    g_db.spCount = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_spCount")), spCountInit);
    g_db.spPlayingIdx = DATABINDING::_DATABINDING_ADD_DATA_INT_BY_HASH(
        rootInt, static_cast<Hash>(vice_radio::joaat("_spPlayingIdx")), -1);

    g_db.lastScreenMode = 0;
    g_db.lastFocusIdx = 0;
    g_db.lastTab = g_tab.load();
    g_db.lastPlayState = 0;
    g_db.lastShuffle = g_shuffle.load() ? 1 : 0;
    g_db.lastVolStep = volStepInit;
    g_db.lastVolFloat = volFloatInit;
    g_db.lastIsEmpty = isEmptyInit;
    g_db.lastMp3Count = mp3CountInit;
    g_db.lastMp3PlayingIdx = -1;
    g_db.lastSpCount = spCountInit;
    g_db.lastSpPlayingIdx = -1;
    g_db.ready = true;

    char logBuf[192]{};
    std::snprintf(logBuf, sizeof(logBuf),
                  "Vice Music: DATABINDING iniciado (root=0x%08X, screen=0x%08X, tab=0x%08X)",
                  g_db.root, g_db.screenMode, g_db.tab);
    logLine(logBuf);
}

void shutdownDatabinding() {
    if (!g_db.ready || g_db.root == 0) return;
    if (nativeExists(0xFABE0D25F5166C72ull)) {
        DATABINDING::_DATABINDING_REMOVE_DATA_ENTRY(g_db.root);
    }
    g_db.ready = false;
    g_db.root = 0;
}

void writeDbIntIfChanged(Hash handle, int value, int& cache) {
    if (handle != 0 && value != cache) {
        DATABINDING::_DATABINDING_WRITE_DATA_INT(static_cast<int>(handle), value);
        cache = value;
    }
}

void syncDatabinding() {
    if (!g_db.ready) return;

    int screenMode = g_phoneAppOpen.load() ? 1 : 0;
    int tab = g_tab.load();
    int src = g_source.load();

    int playState = 0;
    if (src == SOURCE_MP3) {
        if (g_mp3.isPlaying()) playState = 1;
        else if (g_mp3.isPaused()) playState = 3;
    } else if (src == SOURCE_SPOTIFY) {
        if (g_spotify.isPlaying()) playState = 2;
        else if (g_spotify.isPaused()) playState = 3;
    }

    int shuffle = g_shuffle.load() ? 1 : 0;
    int vol = g_volume.load();
    int volStep = std::clamp((vol + 5) / 10, 0, 10);
    float volFloat = static_cast<float>(vol) / 100.0f;

    int mp3Count = std::min(kMaxUiTracks, static_cast<int>(g_mp3.trackCount()));
    int spCount = std::min(kMaxUiTracks, static_cast<int>(g_spotify.getTrackLabels().size()));
    int isEmpty = ((tab == TAB_MP3 ? mp3Count : spCount) == 0) ? 1 : 0;
    int mp3PlayingIdx = (src == SOURCE_MP3 && g_mp3.isPlaying()) ? g_mp3.currentTrackIndex() : -1;
    int spPlayingIdx = (src == SOURCE_SPOTIFY && g_spotify.isPlaying()) ? g_spotify.currentTrackIndex() : -1;

    writeDbIntIfChanged(g_db.screenMode, screenMode, g_db.lastScreenMode);
    writeDbIntIfChanged(g_db.tab, tab, g_db.lastTab);
    writeDbIntIfChanged(g_db.playState, playState, g_db.lastPlayState);
    writeDbIntIfChanged(g_db.shuffle, shuffle, g_db.lastShuffle);
    writeDbIntIfChanged(g_db.volStep, volStep, g_db.lastVolStep);
    if (g_db.volFloat != 0 && std::fabs(volFloat - g_db.lastVolFloat) > 0.005f) {
        DATABINDING::_DATABINDING_WRITE_DATA_FLOAT(static_cast<int>(g_db.volFloat), volFloat);
        g_db.lastVolFloat = volFloat;
    }
    writeDbIntIfChanged(g_db.isEmpty, isEmpty, g_db.lastIsEmpty);
    writeDbIntIfChanged(g_db.mp3Count, mp3Count, g_db.lastMp3Count);
    writeDbIntIfChanged(g_db.mp3PlayingIdx, mp3PlayingIdx, g_db.lastMp3PlayingIdx);
    writeDbIntIfChanged(g_db.spCount, spCount, g_db.lastSpCount);
    writeDbIntIfChanged(g_db.spPlayingIdx, spPlayingIdx, g_db.lastSpPlayingIdx);
}

void playMp3At(int idx) {
    int count = static_cast<int>(g_mp3.trackCount());
    if (count <= 0) {
        g_mp3.rescan();
        count = static_cast<int>(g_mp3.trackCount());
        if (count <= 0) return;
    }
    idx = std::clamp(idx, 0, count - 1);
    g_spotify.pause();
    g_mp3.playTrackByIndex(static_cast<size_t>(idx));
    g_source.store(SOURCE_MP3);
    notifyNowPlaying();
}

void playSpotifyAt(int idx) {
    g_mp3.pause();
    if (g_spotify.usingPremiumSdk()) {
        g_spotify.play();
    } else {
        int count = static_cast<int>(g_spotify.getTrackLabels().size());
        if (count <= 0) {
            g_spotify.ensurePlaylistPrefetched();
            count = static_cast<int>(g_spotify.getTrackLabels().size());
        }
        if (count > 0) {
            idx = std::clamp(idx, 0, count - 1);
            g_spotify.playTrackByIndex(static_cast<size_t>(idx));
        }
    }
    g_source.store(SOURCE_SPOTIFY);
    notifyNowPlaying();
}

void handlePhoneAction(uint32_t paramHash, bool& loggedFocus) {
    static const uint32_t kFocusHash = vice_radio::joaat("VICE_MUSIC_FOCUS");
    static const uint32_t kOpenHash = vice_radio::joaat("VICE_MUSIC_OPEN");
    static const uint32_t kCloseHash = vice_radio::joaat("VM_ACT_CLOSE");
    static const uint32_t kToggleTabHash = vice_radio::joaat("VM_ACT_TOGGLE_TAB");
    static const uint32_t kPlayPauseHash = vice_radio::joaat("VM_ACT_PLAY_PAUSE");
    static const uint32_t kNextHash = vice_radio::joaat("VM_ACT_NEXT");
    static const uint32_t kPrevHash = vice_radio::joaat("VM_ACT_PREV");
    static const uint32_t kVolUpHash = vice_radio::joaat("VM_ACT_VOL_UP");
    static const uint32_t kVolDownHash = vice_radio::joaat("VM_ACT_VOL_DOWN");
    static const uint32_t kShuffleHash = vice_radio::joaat("VM_ACT_SHUFFLE");
    static const uint32_t kStopHash = vice_radio::joaat("VM_ACT_STOP");
    static const uint32_t kRescanHash = vice_radio::joaat("VM_ACT_RESCAN");

    static std::array<uint32_t, kMaxUiTracks> s_mp3ActHashes{};
    static std::array<uint32_t, kMaxUiTracks> s_spActHashes{};
    static bool s_hashesInit = false;
    if (!s_hashesInit) {
        s_hashesInit = true;
        char buf[32]{};
        for (int i = 0; i < kMaxUiTracks; ++i) {
            std::snprintf(buf, sizeof(buf), "VM_ACT_MP3_%d", i);
            s_mp3ActHashes[i] = vice_radio::joaat(buf);
            std::snprintf(buf, sizeof(buf), "VM_ACT_SP_%d", i);
            s_spActHashes[i] = vice_radio::joaat(buf);
        }
    }

    if (paramHash == kFocusHash) {
        if (!loggedFocus) {
            loggedFocus = true;
            logLine("Vice Music: icone focado no celular");
        }
        return;
    }
    if (paramHash == kOpenHash) {
        g_phoneAppOpen.store(true);
        loggedFocus = false;
        g_spotify.ensurePlaylistPrefetched();
        if (g_db.ready && g_db.focusIdx != 0) {
            DATABINDING::_DATABINDING_WRITE_DATA_INT(static_cast<int>(g_db.focusIdx), 0);
            g_db.lastFocusIdx = 0;
        }
        logLine("Vice Music: aberto dentro do celular!");
        return;
    }
    if (!g_phoneAppOpen.load()) {
        return;
    }
    if (paramHash == kCloseHash) {
        g_phoneAppOpen.store(false);
        logLine("Vice Music: voltou para a tela inicial");
        return;
    }
    if (paramHash == kToggleTabHash) {
        int nextTab = (g_tab.load() == TAB_MP3) ? TAB_SPOTIFY : TAB_MP3;
        g_tab.store(nextTab);
        saveConfig();
        if (nextTab == TAB_SPOTIFY) {
            g_spotify.ensurePlaylistPrefetched();
        }
        return;
    }
    if (paramHash == kPlayPauseHash) {
        int src = g_source.load();
        if (src == SOURCE_MP3) {
            g_mp3.togglePlayPause();
        } else if (src == SOURCE_SPOTIFY) {
            g_spotify.togglePlayPause();
        } else if (g_tab.load() == TAB_MP3) {
            playMp3At(0);
        } else {
            playSpotifyAt(0);
        }
        return;
    }
    if (paramHash == kNextHash) {
        int src = g_source.load();
        if (src == SOURCE_MP3) {
            g_mp3.next();
            notifyNowPlaying();
        } else if (src == SOURCE_SPOTIFY) {
            g_spotify.next();
            notifyNowPlaying();
        }
        return;
    }
    if (paramHash == kPrevHash) {
        int src = g_source.load();
        if (src == SOURCE_MP3) {
            g_mp3.prev();
            notifyNowPlaying();
        } else if (src == SOURCE_SPOTIFY) {
            g_spotify.prev();
            notifyNowPlaying();
        }
        return;
    }
    if (paramHash == kVolUpHash) {
        g_volume.store(std::clamp(g_volume.load() + 10, 0, 100));
        saveConfig();
        return;
    }
    if (paramHash == kVolDownHash) {
        g_volume.store(std::clamp(g_volume.load() - 10, 0, 100));
        saveConfig();
        return;
    }
    if (paramHash == kShuffleHash) {
        bool ns = !g_shuffle.load();
        g_shuffle.store(ns);
        g_mp3.setShuffle(ns);
        g_spotify.setShuffle(ns);
        saveConfig();
        return;
    }
    if (paramHash == kStopHash) {
        g_mp3.stop();
        g_spotify.stop();
        g_source.store(SOURCE_NONE);
        return;
    }
    if (paramHash == kRescanHash) {
        g_mp3.rescan();
        g_spotify.rescan();
        showNotification("Vice Music: lista atualizada!");
        return;
    }

    for (int i = 0; i < kMaxUiTracks; ++i) {
        if (paramHash == s_mp3ActHashes[i]) {
            playMp3At(i);
            return;
        }
        if (paramHash == s_spActHashes[i]) {
            playSpotifyAt(i);
            return;
        }
    }
}

void pollNativePhoneUiEvents(bool nativePhone) {
    static bool s_loggedFocus = false;
    if (!nativePhone) {
        if (g_phoneAppOpen.exchange(false)) {
            syncDatabinding();
        }
        s_loggedFocus = false;
        return;
    }

    static const Hash kModChannel = static_cast<Hash>(vice_radio::joaat("ARCADE_GAME"));
    for (int iter = 0; iter < 16 && UIEVENTS::EVENTS_UI_IS_PENDING(kModChannel); ++iter) {
        uint64_t evt[4]{};
        if (!UIEVENTS::EVENTS_UI_PEEK_MESSAGE(kModChannel, reinterpret_cast<Any>(evt))) {
            break;
        }
        const uint32_t* words = reinterpret_cast<const uint32_t*>(evt);
        std::array<uint32_t, 8> copied{};
        for (int i = 0; i < 8; ++i) copied[i] = words[i];
        UIEVENTS::EVENTS_UI_POP_MESSAGE(kModChannel);

        for (int i = 0; i < 8; ++i) {
            if (copied[i] != 0) {
                handlePhoneAction(copied[i], s_loggedFocus);
            }
        }
    }
}

void scriptMain() {
    g_running.store(true);
    loadConfig();

    g_mp3.setShuffle(g_shuffle.load());
    g_mp3.start(g_musicsDir);

    g_spotify.configure(
        g_cfg.spotifyMode,
        g_cfg.spotifyPlaylist,
        g_cfg.spotifyClientId,
        g_cfg.spotifyRefreshToken,
        g_cfg.spotifyPort,
        [](const std::string& newToken) {
            if (!g_iniPath.empty() && !newToken.empty()) {
                WritePrivateProfileStringA("spotify", "spotify_refresh_token", newToken.c_str(), g_iniPath.c_str());
            }
        });
    g_spotify.setShuffle(g_shuffle.load());
    g_spotify.start();
    g_spotify.ensurePlaylistPrefetched();

    showNotification("Vice Music pronto no celular");

    uint64_t lastMp3Seq = 0;

    while (g_running.load()) {
        Ped playerPed = PLAYER::PLAYER_PED_ID();
        if (!g_db.ready && playerPed.valid()) {
            initDatabinding();
        }
        bool nativePhone = (playerPed.valid() && PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(playerPed, FALSE) != 0);

        float vol01 = static_cast<float>(g_volume.load()) / 100.0f;
        g_mp3.setVolume01(vol01);
        g_spotify.setVolume01(vol01);

        g_mp3.tick();
        g_spotify.tick();

        uint64_t seq = g_mp3.trackChangeSeq();
        if (seq != lastMp3Seq) {
            lastMp3Seq = seq;
            if (g_source.load() == SOURCE_MP3 && g_mp3.isPlaying()) {
                notifyNowPlaying();
            }
        }

        pollNativePhoneUiEvents(nativePhone);
        syncDatabinding();

        WAIT(0);
    }

    shutdownDatabinding();
    g_mp3.shutdown();
    g_spotify.shutdown();
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_module = hModule;
        resolvePaths(hModule);
        scriptRegister(hModule, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_running.store(false);
        g_mp3.shutdown();
        g_spotify.shutdown();
        scriptUnregister(hModule);
    }
    return TRUE;
}
