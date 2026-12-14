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
#include <atomic>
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
#include "safe_mem.h"
#include "native_wheel.h"
#include "native_text_song.h"
#include "native_logo.h"

namespace {

enum RadioStation : int {
    STATION_OFF      = 0,  // Radio do jogo ou desligada
    STATION_CLASSICS = 1,  // VICE CLASSICS (.mp3 em mods\musics\)
    STATION_TOPS     = 2,  // VICE TOPS (Spotify direto: premium padrao / free)
};

struct RadioConfig {
    int volume = 80;
    bool shuffle = true;
    float outsideRangeMeters = 30.0f;
    bool playOutsideCar = true;
    bool showBanner = true;

    vice_radio::SpotifyMode spotifyMode = vice_radio::SpotifyMode::Premium;
    std::string spotifyPlaylist = "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M";
    std::string spotifyClientId;
    int spotifyPort = 27654;
    std::string spotifyRefreshToken;
};

HMODULE g_module = nullptr;
std::string g_baseDir;
std::string g_iniPath;
std::wstring g_musicsDir;
std::wstring g_iconClassicsW;
std::wstring g_iconTopsW;
RadioConfig g_cfg{};

vice_radio::Mp3Station g_mp3;
vice_radio::SpotifyDirectStation g_spotify;
vice_radio::NativeWheelInjector g_wheel;
vice_radio::NativeTextSongHook g_textSongHook;
vice_radio::NativeLogoHook g_logoHook;

std::atomic<bool> g_running{false};
std::atomic<int> g_station{STATION_OFF};
std::atomic<int> g_volume{80};
std::atomic<bool> g_shuffle{true};
std::atomic<float> g_outsideRange{30.0f};
std::atomic<bool> g_playOutsideCar{true};
std::atomic<bool> g_showBanner{true};
std::atomic<bool> g_inVehicle{false};

vice_radio::VehicleRadioTracker g_vehTracker{};

std::atomic<int> g_lastGameTimer{-1};
std::atomic<ULONGLONG> g_lastGameTimerAdvanceMs{0};

std::atomic<bool> g_reqApplyState{true};
std::atomic<bool> g_reqTogglePlay{false};
std::atomic<bool> g_reqNext{false};
std::atomic<bool> g_reqPrev{false};
std::atomic<bool> g_reqRescan{false};

// 3D vehicle audio tracking (runs on GTA script fiber)
Entity g_radioVehicle{};
vice_radio::Vec3 g_lastVehPos{0.0f, 0.0f, 0.0f};
bool g_hasRadioVehicle = false;
vice_radio::SpatialParams g_lastSpatial{};

void vhLog(const char* msg) {
    if (msg) logLine(msg);
}

bool isViceMapOrPausedActive() {
    static ULONGLONG lastCheckMs = 0;
    static bool cachedViceMapVisible = false;
    const ULONGLONG now = GetTickCount64();
    if (now - lastCheckMs >= 250ULL) {
        lastCheckMs = now;
        HWND vm = FindWindowW(L"ViceMapOverlayClass", nullptr);
        cachedViceMapVisible = (vm && IsWindowVisible(vm));
    }
    if (cachedViceMapVisible) return true;
    const ULONGLONG adv = g_lastGameTimerAdvanceMs.load(std::memory_order_relaxed);
    if (adv != 0 && (now - adv) > 220ULL) return true;
    return false;
}

std::string getIniString(const char* section, const char* key, const char* defVal, const char* path) {
    char buf[512]{};
    GetPrivateProfileStringA(section, key, defVal, buf, sizeof(buf), path);
    return vice_radio::trimUtf8(buf);
}

void writeIniDefaultsIfMissing() {
    if (g_iniPath.empty()) return;
    if (GetPrivateProfileIntA("vice_radio", "volume", -1, g_iniPath.c_str()) < 0) {
        WritePrivateProfileStringA("vice_radio", "volume", "80", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "shuffle", "1", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "outside_range_meters", "30", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "play_outside_car", "1", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "show_banner", "1", g_iniPath.c_str());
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
    std::wstring wdir;
    if (wn > 0 && wn < MAX_PATH) {
        std::wstring wp(wbuf, wn);
        size_t s = wp.find_last_of(L"\\/");
        wdir = (s == std::wstring::npos) ? L"" : wp.substr(0, s + 1);
    }
    g_musicsDir = wdir + L"musics";
    g_iconClassicsW = wdir + L"radio_icons\\vice_classics.png";
    g_iconTopsW = wdir + L"radio_icons\\vice_tops.png";
}

void loadConfig() {
    if (g_iniPath.empty()) return;
    writeIniDefaultsIfMissing();

    int vol = GetPrivateProfileIntA("vice_radio", "volume", 80, g_iniPath.c_str());
    g_cfg.volume = std::clamp(vol, 0, 100);
    g_cfg.shuffle = GetPrivateProfileIntA("vice_radio", "shuffle", 1, g_iniPath.c_str()) != 0;
    int range = GetPrivateProfileIntA("vice_radio", "outside_range_meters", 30, g_iniPath.c_str());
    g_cfg.outsideRangeMeters = static_cast<float>(std::clamp(range, 5, 100));
    g_cfg.playOutsideCar = GetPrivateProfileIntA("vice_radio", "play_outside_car", 1, g_iniPath.c_str()) != 0;
    g_cfg.showBanner = GetPrivateProfileIntA("vice_radio", "show_banner", 1, g_iniPath.c_str()) != 0;

    std::string modeStr = getIniString("spotify", "spotify_mode", "premium", g_iniPath.c_str());
    g_cfg.spotifyMode = vice_radio::parseSpotifyMode(modeStr);
    g_cfg.spotifyPlaylist = getIniString("spotify", "spotify_playlist",
                                         "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M", g_iniPath.c_str());
    g_cfg.spotifyClientId = getIniString("spotify", "spotify_client_id", "", g_iniPath.c_str());
    g_cfg.spotifyPort = GetPrivateProfileIntA("spotify", "spotify_port", 27654, g_iniPath.c_str());
    g_cfg.spotifyRefreshToken = getIniString("spotify", "spotify_refresh_token", "", g_iniPath.c_str());

    g_volume.store(g_cfg.volume);
    g_shuffle.store(g_cfg.shuffle);
    g_outsideRange.store(g_cfg.outsideRangeMeters);
    g_playOutsideCar.store(g_cfg.playOutsideCar);
    g_showBanner.store(g_cfg.showBanner);
}

void saveConfig() {
    if (g_iniPath.empty()) return;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_volume.load());
    WritePrivateProfileStringA("vice_radio", "volume", buf, g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "shuffle", g_shuffle.load() ? "1" : "0", g_iniPath.c_str());
}

void applyStationPlayback(bool audibleNow) {
    const int st = g_station.load();
    if (st == STATION_CLASSICS) {
        g_spotify.pause();
        if (audibleNow) {
            g_mp3.play();
        } else {
            g_mp3.pause();
        }
    } else if (st == STATION_TOPS) {
        g_mp3.pause();
        if (audibleNow) {
            g_spotify.play();
        } else {
            g_spotify.pause();
        }
    } else {
        g_mp3.pause();
        g_spotify.pause();
    }
}

void onKeyboard(DWORD key,
                WORD /*repeats*/,
                BYTE /*scanCode*/,
                BOOL /*isExtended*/,
                BOOL /*isWithAlt*/,
                BOOL wasDownBefore,
                BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;
    if (isViceMapOrPausedActive()) return;

    const int st = g_station.load();
    if (st != STATION_CLASSICS && st != STATION_TOPS) return;

    switch (key) {
        case VK_PAUSE:
            g_reqTogglePlay.store(true);
            break;

        case VK_END:
        case VK_OEM_6:  // ']'
            g_reqNext.store(true);
            break;

        case VK_HOME:
        case VK_OEM_4:  // '['
            g_reqPrev.store(true);
            break;

        case VK_OEM_PLUS:
        case VK_ADD:
            g_volume.store(std::clamp(g_volume.load() + 5, 0, 100));
            saveConfig();
            break;

        case VK_OEM_MINUS:
        case VK_SUBTRACT:
            g_volume.store(std::clamp(g_volume.load() - 5, 0, 100));
            saveConfig();
            break;

        case VK_OEM_5: {  // '\'
            const bool ns = !g_shuffle.load();
            g_shuffle.store(ns);
            g_mp3.setShuffle(ns);
            g_spotify.setShuffle(ns);
            saveConfig();
            showNotification(ns ? "Vice Radio: Shuffle ON" : "Vice Radio: Shuffle OFF");
            break;
        }

        case VK_INSERT:
            g_reqRescan.store(true);
            break;

        default:
            break;
    }
}

void drawShadowText(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    drawText(utf8, x + 0.0010f, y + 0.0016f, size, 0x000000CC, align);
    drawText(utf8, x, y, size, rgba, align);
}

void drawWheelOverlayCard() {
    if (!g_showBanner.load() || !g_inVehicle.load()) return;
    const int st = g_station.load();
    if (st != STATION_CLASSICS && st != STATION_TOPS) return;

    const ULONGLONG now = GetTickCount64();
    const uint64_t wheelSeen = g_textSongHook.wheelOpenMs();
    if (wheelSeen == 0 || (now - wheelSeen) > 350ULL) return;
    if (isViceMapOrPausedActive()) return;

    const float x = 0.018f;
    const float w = 0.195f;

    // Bloco TOCANDO AGORA
    const float npY = 0.285f;
    const float npH = 0.092f;
    drawRect(x, npY, w, npH, 0x11131CD8);
    drawRect(x, npY, 0.0028f, npH, (st == STATION_CLASSICS) ? 0xD62E88FF : 0x1DB954FF);
    drawShadowText(st == STATION_CLASSICS ? "VICE CLASSICS  [MP3]" : "VICE TOPS  [SPOTIFY]",
                   x + 0.010f, npY + 0.010f, 0.0165f, 0xFFFFFFFF, 0);
    drawRect(x + 0.010f, npY + 0.032f, w - 0.020f, 0.0015f, 0xFFFFFF33);

    const std::string title = vice_radio::truncateUtf8Ellipsis(
        st == STATION_CLASSICS ? g_mp3.currentTrackTitle() : g_spotify.currentTrackTitle(), 32);
    const std::string artist = vice_radio::truncateUtf8Ellipsis(
        st == STATION_CLASSICS ? g_mp3.currentTrackArtist() : g_spotify.currentTrackArtist(), 32);
    drawShadowText(title.c_str(), x + 0.010f, npY + 0.042f, 0.0155f, 0xFFFFFFFF, 0);
    drawShadowText(artist.c_str(), x + 0.010f, npY + 0.064f, 0.0140f, 0xC8D0E0EE, 0);

    // Bloco CONTROLES
    const float cY = npY + npH + 0.010f;
    const float cH = 0.145f;
    drawRect(x, cY, w, cH, 0x11131CD8);
    drawRect(x, cY, 0.0028f, cH, 0xFFFFFF55);
    drawShadowText("CONTROLES DA RADIO", x + 0.010f, cY + 0.009f, 0.015f, 0xFFFFFFFF, 0);
    drawRect(x + 0.010f, cY + 0.030f, w - 0.020f, 0.0015f, 0xFFFFFF33);

    char volLine[64]{};
    std::snprintf(volLine, sizeof(volLine), "+ / -      Volume (%d%%)", g_volume.load());
    const char* lines[5] = {
        "Pause     Play / Pausar",
        "End / ]    Proxima musica",
        "Home / [   Musica anterior",
        volLine,
        "\\ / Ins    Shuffle / Recarregar",
    };
    for (int i = 0; i < 5; ++i) {
        drawShadowText(lines[i], x + 0.010f, cY + 0.039f + static_cast<float>(i) * 0.020f,
                       0.0135f, 0xDCE3F0EE, 0);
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

    g_textSongHook.install(&vhLog, &getGameBase);

    keyboardHandlerRegister(onKeyboard);
    showNotification("Vice Radio no carrossel nativo pronto!");

    bool prevInVeh = false;
    bool prevAudible = true;
    int prevAppliedStation = -1;
    bool prevTextReady = false;
    bool announcedWheel = false;
    uint64_t lastMp3Seq = 0;
    ULONGLONG lastInjectAttemptMs = 0;
    ULONGLONG lastSongMetaSyncMs = 0;

    while (g_running.load()) {
        const ULONGLONG now = GetTickCount64();

        const int curGt = MISC::GET_GAME_TIMER();
        if (curGt != g_lastGameTimer.load(std::memory_order_relaxed)) {
            g_lastGameTimer.store(curGt, std::memory_order_relaxed);
            g_lastGameTimerAdvanceMs.store(now, std::memory_order_relaxed);
        }

        // Maintain native hooks + dual-station wheel injection (0 VirtualQuery per normal frame)
        const bool alreadyInjected = g_wheel.isInjected();
        const ULONGLONG retryInterval = alreadyInjected ? 10000ULL : 500ULL;
        if (now - lastInjectAttemptMs >= retryInterval) {
            lastInjectAttemptMs = now;
            if (!g_textSongHook.isInstalled()) {
                g_textSongHook.install(&vhLog, &getGameBase);
            }
            if (!g_textSongHook.isReady()) {
                g_textSongHook.tryBuildFromTemplate(&vhLog);
            }
            const bool textReadyNow = g_textSongHook.isReady();
            const bool stillOnWheel = alreadyInjected ? g_wheel.verifyOnWheel() : false;
            if (!stillOnWheel) {
                if (g_wheel.inject(&vhLog, &getGameBase,
                                   g_textSongHook.classicsLabelHash(),
                                   g_textSongHook.topsLabelHash())) {
                    if (!announcedWheel) {
                        announcedWheel = true;
                        vhLog("ViceRadio: VICE CLASSICS e VICE TOPS ativos no carrossel nativo!");
                    }
                }
            } else if (textReadyNow && !prevTextReady) {
                g_wheel.updateLabels(&vhLog, g_textSongHook.classicsLabelHash(), g_textSongHook.topsLabelHash());
            }
            prevTextReady = textReadyNow;
        }

        Ped playerPed = PLAYER::PLAYER_PED_ID();
        const bool inVeh = (playerPed.valid() && PED::IS_PED_IN_ANY_VEHICLE(playerPed, FALSE, FALSE, FALSE) != 0);
        g_inVehicle.store(inVeh);

        vice_radio::Vec3 playerPos{0.0f, 0.0f, 0.0f};
        vice_radio::Vec3 camPos{0.0f, 0.0f, 0.0f};
        float camYawDeg = 0.0f;
        if (playerPed.valid()) {
            Vector3 pp = ENTITY::GET_ENTITY_COORDS(playerPed, TRUE);
            playerPos = {pp.x, pp.y, pp.z};
            Vector3 cp = CAM::GET_FINAL_RENDERED_CAM_COORD();
            camPos = {cp.x, cp.y, cp.z};
            Vector3 cr = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
            if (cr.x == 0.0f && cr.y == 0.0f && cr.z == 0.0f) {
                cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
            }
            camYawDeg = cr.z;
        }

        bool vehAlive = false;
        int resolvedStation = STATION_OFF;
        if (inVeh) {
            Entity curVeh = PED::GET_VEHICLE_PED_IS_USING(playerPed, FALSE);
            if (curVeh.valid() && ENTITY::DOES_ENTITY_EXIST(curVeh)) {
                g_radioVehicle = curVeh;
                g_hasRadioVehicle = true;
                Vector3 vp = ENTITY::GET_ENTITY_COORDS(curVeh, TRUE);
                g_lastVehPos = {vp.x, vp.y, vp.z};
                vehAlive = true;
            }

            const int nativeCustom = g_wheel.activeStation();
            const uint64_t curPtr = g_wheel.currentStationPtr();
            resolvedStation = g_vehTracker.update(
                true, vehAlive,
                curVeh.valid() ? curVeh.a : 0ULL,
                curVeh.valid() ? curVeh.b : 0ULL,
                nativeCustom, curPtr,
                g_playOutsideCar.load(),
                now, g_textSongHook.wheelOpenMs());

            g_textSongHook.setPlayerVehicleHint(
                curVeh.valid() ? curVeh.a : 0ULL,
                curVeh.valid() ? curVeh.b : 0ULL,
                resolvedStation);
        } else {
            g_textSongHook.setPlayerVehicleHint(0ULL, 0ULL, 0);
            if (g_hasRadioVehicle && g_radioVehicle.valid()) {
                if (ENTITY::DOES_ENTITY_EXIST(g_radioVehicle) && !ENTITY::IS_ENTITY_DEAD(g_radioVehicle)) {
                    Vector3 vp = ENTITY::GET_ENTITY_COORDS(g_radioVehicle, TRUE);
                    g_lastVehPos = {vp.x, vp.y, vp.z};
                    vehAlive = true;
                } else {
                    g_hasRadioVehicle = false;
                    g_radioVehicle = Entity{};
                }
            }
            resolvedStation = g_vehTracker.update(
                false, vehAlive,
                0ULL, 0ULL, 0, 0ULL,
                g_playOutsideCar.load(),
                now, g_textSongHook.wheelOpenMs());

            if (prevInVeh && (resolvedStation == STATION_CLASSICS || resolvedStation == STATION_TOPS)) {
                vice_radio::logFmt(&vhLog, "ViceRadio: saiu do carro com %s ativo (audio 3D externo)",
                                   resolvedStation == STATION_CLASSICS ? "VICE CLASSICS" : "VICE TOPS");
            }
        }
        g_station.store(resolvedStation);
        prevInVeh = inVeh;

        // Update native wheel song/artist strings at most every 250ms (or immediately on MP3 track change)
        const uint64_t mp3SeqNow = g_mp3.trackChangeSeq();
        if (mp3SeqNow != lastMp3Seq || (now - lastSongMetaSyncMs) >= 250ULL) {
            lastMp3Seq = mp3SeqNow;
            lastSongMetaSyncMs = now;
            g_textSongHook.setStationSong(0, g_mp3.currentTrackTitle(), g_mp3.currentTrackArtist());
            g_textSongHook.setStationSong(1, g_spotify.currentTrackTitle(), g_spotify.currentTrackArtist());
        }

        const vice_radio::SpatialParams sp = vice_radio::computeSpatialParams(
            inVeh,
            vehAlive && g_playOutsideCar.load(),
            playerPos,
            g_lastVehPos,
            camPos,
            camYawDeg,
            static_cast<float>(g_volume.load()) / 100.0f,
            g_outsideRange.load());
        g_lastSpatial = sp;

        g_mp3.setSpatial(sp.gain, sp.pan, sp.muffle);
        g_spotify.setSpatial(sp.gain, sp.pan, sp.muffle);

        const int stNow = g_station.load();
        if (g_reqApplyState.exchange(false) || (sp.audible != prevAudible) || (stNow != prevAppliedStation)) {
            applyStationPlayback(sp.audible);
            prevAudible = sp.audible;
            prevAppliedStation = stNow;
        }

        if (g_reqTogglePlay.exchange(false)) {
            if (stNow == STATION_CLASSICS) g_mp3.togglePlayPause();
            else if (stNow == STATION_TOPS) g_spotify.togglePlayPause();
        }
        if (g_reqNext.exchange(false)) {
            if (stNow == STATION_CLASSICS) g_mp3.next();
            else if (stNow == STATION_TOPS) g_spotify.next();
        }
        if (g_reqPrev.exchange(false)) {
            if (stNow == STATION_CLASSICS) g_mp3.prev();
            else if (stNow == STATION_TOPS) g_spotify.prev();
        }
        if (g_reqRescan.exchange(false)) {
            g_mp3.rescan();
            g_spotify.rescan();
            showNotification("Vice Radio: musicas atualizadas!");
        }

        g_mp3.tick();
        g_spotify.tick();

        drawWheelOverlayCard();
        WAIT(0);
    }

    keyboardHandlerUnregister(onKeyboard);
    g_logoHook.stop();
    g_textSongHook.uninstall();
    g_wheel.shutdown();
    g_mp3.shutdown();
    g_spotify.shutdown();
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_module = hModule;
        resolvePaths(hModule);
        // Hook DirectStorage logo reads early before GTA VI loads ttdb_ui.ttpf
        g_logoHook.start(&vhLog, &getGameBase, g_iconClassicsW, g_iconTopsW);
        scriptRegister(hModule, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_running.store(false);
        keyboardHandlerUnregister(onKeyboard);
        g_logoHook.stop();
        g_textSongHook.uninstall();
        g_wheel.shutdown();
        g_mp3.shutdown();
        g_spotify.shutdown();
        scriptUnregister(hModule);
    }
    return TRUE;
}
