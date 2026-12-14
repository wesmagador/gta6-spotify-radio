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

namespace {

enum RadioStation : int {
    STATION_OFF = 0,       // Desligado (usa radio normal do jogo sem interferir)
    STATION_CLASSICS = 1,  // Vice Classics (.mp3 em mods\musics\)
    STATION_TOPS = 2,      // Vice Tops (Spotify direto: premium padrao / free)
    STATION_COUNT = 3,
};

struct RadioConfig {
    int station = STATION_OFF;
    int volume = 80;
    bool shuffle = true;
    float outsideRangeMeters = 30.0f;
    bool playOutsideCar = true;
    bool showBanner = true;
    bool autoYieldNativeRadio = false;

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
RadioConfig g_cfg{};

vice_radio::Mp3Station g_mp3;
vice_radio::SpotifyDirectStation g_spotify;

std::atomic<bool> g_running{false};
std::atomic<bool> g_carouselOpen{false};
std::atomic<int> g_station{STATION_OFF};
std::atomic<int> g_lastCustomStation{STATION_CLASSICS};
std::atomic<int> g_volume{80};
std::atomic<bool> g_shuffle{true};
std::atomic<float> g_outsideRange{30.0f};
std::atomic<bool> g_playOutsideCar{true};
std::atomic<bool> g_showBanner{true};
std::atomic<bool> g_autoYieldNative{false};
std::atomic<bool> g_inVehicle{false};

std::atomic<bool> g_reqApplyState{true};
std::atomic<bool> g_reqTogglePlay{false};
std::atomic<bool> g_reqNext{false};
std::atomic<bool> g_reqPrev{false};
std::atomic<bool> g_reqRescan{false};

ULONGLONG g_carouselUntilMs = 0;

// 3D vehicle audio tracking (runs on GTA script fiber)
Entity g_radioVehicle{};
vice_radio::Vec3 g_lastVehPos{0.0f, 0.0f, 0.0f};
bool g_hasRadioVehicle = false;
int g_lastNativeStationIdx = -1;
vice_radio::SpatialParams g_lastSpatial{};

// Square PNG cover textures loaded via ViceHook for the 2 custom stations
int g_texClassics = -1;
int g_texTops = -1;
bool g_texturesLoaded = false;

std::string getIniString(const char* section, const char* key, const char* defVal, const char* path) {
    char buf[512]{};
    GetPrivateProfileStringA(section, key, defVal, buf, sizeof(buf), path);
    return vice_radio::trimUtf8(buf);
}

void writeIniDefaultsIfMissing() {
    if (g_iniPath.empty()) return;
    if (GetPrivateProfileIntA("vice_radio", "volume", -1, g_iniPath.c_str()) < 0) {
        WritePrivateProfileStringA("vice_radio", "station", "0", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "volume", "80", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "shuffle", "1", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "outside_range_meters", "30", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "play_outside_car", "1", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "show_banner", "1", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "auto_yield_native_radio", "0", g_iniPath.c_str());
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

    int st = GetPrivateProfileIntA("vice_radio", "station", STATION_OFF, g_iniPath.c_str());
    if (st != STATION_CLASSICS && st != STATION_TOPS) st = STATION_OFF;
    g_cfg.station = st;

    int vol = GetPrivateProfileIntA("vice_radio", "volume", 80, g_iniPath.c_str());
    g_cfg.volume = std::clamp(vol, 0, 100);

    g_cfg.shuffle = GetPrivateProfileIntA("vice_radio", "shuffle", 1, g_iniPath.c_str()) != 0;
    int range = GetPrivateProfileIntA("vice_radio", "outside_range_meters", 30, g_iniPath.c_str());
    g_cfg.outsideRangeMeters = static_cast<float>(std::clamp(range, 5, 100));
    g_cfg.playOutsideCar = GetPrivateProfileIntA("vice_radio", "play_outside_car", 1, g_iniPath.c_str()) != 0;
    g_cfg.showBanner = GetPrivateProfileIntA("vice_radio", "show_banner", 1, g_iniPath.c_str()) != 0;
    g_cfg.autoYieldNativeRadio = GetPrivateProfileIntA("vice_radio", "auto_yield_native_radio", 0, g_iniPath.c_str()) != 0;

    std::string modeStr = getIniString("spotify", "spotify_mode", "premium", g_iniPath.c_str());
    g_cfg.spotifyMode = vice_radio::parseSpotifyMode(modeStr);
    g_cfg.spotifyPlaylist = getIniString("spotify", "spotify_playlist",
                                         "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M", g_iniPath.c_str());
    g_cfg.spotifyClientId = getIniString("spotify", "spotify_client_id", "", g_iniPath.c_str());
    g_cfg.spotifyPort = GetPrivateProfileIntA("spotify", "spotify_port", 27654, g_iniPath.c_str());
    g_cfg.spotifyRefreshToken = getIniString("spotify", "spotify_refresh_token", "", g_iniPath.c_str());

    g_station.store(g_cfg.station);
    if (g_cfg.station == STATION_CLASSICS || g_cfg.station == STATION_TOPS) {
        g_lastCustomStation.store(g_cfg.station);
    }
    g_volume.store(g_cfg.volume);
    g_shuffle.store(g_cfg.shuffle);
    g_outsideRange.store(g_cfg.outsideRangeMeters);
    g_playOutsideCar.store(g_cfg.playOutsideCar);
    g_showBanner.store(g_cfg.showBanner);
    g_autoYieldNative.store(g_cfg.autoYieldNativeRadio);
}

void saveConfig() {
    if (g_iniPath.empty()) return;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_station.load());
    WritePrivateProfileStringA("vice_radio", "station", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", g_volume.load());
    WritePrivateProfileStringA("vice_radio", "volume", buf, g_iniPath.c_str());

    WritePrivateProfileStringA("vice_radio", "shuffle", g_shuffle.load() ? "1" : "0", g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "play_outside_car", g_playOutsideCar.load() ? "1" : "0", g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "show_banner", g_showBanner.load() ? "1" : "0", g_iniPath.c_str());
}

void loadStationTextures() {
    if (g_texturesLoaded) return;
    g_texturesLoaded = true;
    const char* classicsRel = "radio_icons\\vice_classics.png";
    const char* topsRel = "radio_icons\\vice_tops.png";

    g_texClassics = createTexture((g_baseDir + classicsRel).c_str());
    if (g_texClassics < 0) g_texClassics = createTexture(classicsRel);

    g_texTops = createTexture((g_baseDir + topsRel).c_str());
    if (g_texTops < 0) g_texTops = createTexture(topsRel);
}

void triggerCarouselFlash(DWORD durationMs = 3200) {
    if (g_showBanner.load() && g_inVehicle.load()) {
        g_carouselUntilMs = GetTickCount64() + durationMs;
    }
}

void drawShadowText(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    drawText(utf8, x + 0.0011f, y + 0.0018f, size, 0x000000CC, align);
    drawText(utf8, x, y, size, rgba, align);
}

const char* stationNameUtf8(int st) {
    if (st == STATION_CLASSICS) return "VICE CLASSICS";
    if (st == STATION_TOPS) return "VICE TOPS";
    return "DESLIGADO";
}

std::string currentSubtitleUtf8(int st) {
    if (st == STATION_CLASSICS) {
        std::string lbl = g_mp3.currentTrackLabel();
        if (!g_mp3.isPlaying() && g_mp3.trackCount() > 0 && !g_lastSpatial.audible) {
            return lbl + "  (Afastado do veiculo)";
        }
        return lbl;
    }
    if (st == STATION_TOPS) {
        return g_spotify.currentTrackLabel() + "  [" + g_spotify.modeBadge() + "]";
    }
    return "Radio customizada desligada";
}

void applyStationPlayback(bool audibleNow) {
    int st = g_station.load();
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

void selectStation(int st, bool flash) {
    if (st != STATION_CLASSICS && st != STATION_TOPS) {
        st = STATION_OFF;
    } else {
        g_lastCustomStation.store(st);
    }
    g_station.store(st);
    g_reqApplyState.store(true);
    saveConfig();
    if (flash && (st == STATION_CLASSICS || st == STATION_TOPS)) {
        triggerCarouselFlash(3200);
    }
}

void toggleCustomStation(bool flash) {
    int cur = g_station.load();
    int next = (cur == STATION_CLASSICS) ? STATION_TOPS : STATION_CLASSICS;
    selectStation(next, flash);
}

void onKeyboard(DWORD key,
                WORD /*repeats*/,
                BYTE /*scanCode*/,
                BOOL /*isExtended*/,
                BOOL /*isWithAlt*/,
                BOOL wasDownBefore,
                BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;

    if (key == VK_F6) {
        // So ativa o carrossel com F6 quando estiver dentro de um veiculo
        if (!g_inVehicle.load()) {
            g_carouselOpen.store(false);
            g_carouselUntilMs = 0;
            return;
        }
        bool openNow = !g_carouselOpen.load();
        if (openNow && g_station.load() == STATION_OFF) {
            selectStation(g_lastCustomStation.load(), false);
        }
        g_carouselOpen.store(openNow);
        if (!openNow) g_carouselUntilMs = 0;
        return;
    }

    if (!g_carouselOpen.load() || !g_inVehicle.load()) return;

    switch (key) {
        case VK_ESCAPE:
        case VK_BACK:
        case VK_RETURN:
        case VK_SPACE:
        case VK_GAMEPAD_A:
        case VK_GAMEPAD_B:
            g_carouselOpen.store(false);
            g_carouselUntilMs = 0;
            break;

        case VK_LEFT:
        case 'Q':
        case VK_GAMEPAD_LEFT_SHOULDER:
        case VK_GAMEPAD_DPAD_LEFT:
        case VK_RIGHT:
        case 'E':
        case VK_TAB:
        case VK_GAMEPAD_RIGHT_SHOULDER:
        case VK_GAMEPAD_DPAD_RIGHT:
            toggleCustomStation(true);
            break;

        case 'X':
        case VK_DELETE:
        case VK_GAMEPAD_X:
            selectStation(STATION_OFF, false);
            g_carouselOpen.store(false);
            g_carouselUntilMs = 0;
            break;

        case 'N':
        case VK_OEM_6:  // ']'
            g_reqNext.store(true);
            triggerCarouselFlash(3000);
            break;

        case 'B':
        case VK_OEM_4:  // '['
            g_reqPrev.store(true);
            triggerCarouselFlash(3000);
            break;

        case 'P':
        case VK_GAMEPAD_Y:
            g_reqTogglePlay.store(true);
            break;

        case VK_UP:
        case VK_OEM_PLUS:
        case VK_ADD:
        case VK_GAMEPAD_DPAD_UP:
            g_volume.store(std::clamp(g_volume.load() + 5, 0, 100));
            saveConfig();
            break;

        case VK_DOWN:
        case VK_OEM_MINUS:
        case VK_SUBTRACT:
        case VK_GAMEPAD_DPAD_DOWN:
            g_volume.store(std::clamp(g_volume.load() - 5, 0, 100));
            saveConfig();
            break;

        case 'S': {
            bool ns = !g_shuffle.load();
            g_shuffle.store(ns);
            g_mp3.setShuffle(ns);
            g_spotify.setShuffle(ns);
            saveConfig();
            break;
        }

        case 'R':
            g_reqRescan.store(true);
            break;

        default:
            break;
    }
}

void drawCarouselHud() {
    if (!g_inVehicle.load()) return;

    bool open = g_carouselOpen.load();
    bool flash = (GetTickCount64() < g_carouselUntilMs);
    if (!open && !flash) return;

    int active = g_station.load();
    if (active != STATION_CLASSICS && active != STATION_TOPS) {
        if (!open) return;
        active = g_lastCustomStation.load();
    }

    loadStationTextures();

    int scrW = GetSystemMetrics(SM_CXSCREEN);
    int scrH = GetSystemMetrics(SM_CYSCREEN);
    float aspect = (scrH > 0 && scrW > 0) ? (static_cast<float>(scrW) / static_cast<float>(scrH)) : (16.0f / 9.0f);

    const float cardW = 0.068f;
    const float cardH = cardW * aspect;
    const float gap = 0.012f;
    const float topY = 0.032f;
    const float centerX = 0.500f;

    float x0 = centerX - cardW - gap * 0.5f;  // VICE CLASSICS
    float x1 = centerX + gap * 0.5f;          // VICE TOPS
    float rowRight = x1 + cardW;

    // Fundo 100% transparente (sem caixa escura opaca), igual ao carrossel nativo do GTA VI

    // Trilho vertical esquerdo: VEICULO / RADIO / SOB DEMANDA
    const float railLabelX = x0 - 0.042f;
    const float railDotX = x0 - 0.033f;
    drawRect(railDotX + 0.0020f, topY + 0.016f, 0.0014f, cardH - 0.030f, 0xFFFFFF66);
    drawShadowText("VEICULO", railLabelX, topY + 0.008f, 0.0155f, 0xE6EBF5CC, 2);
    drawRect(railDotX, topY + 0.015f, 0.0052f, 0.0052f * aspect, 0xFFFFFF88);

    drawShadowText("RADIO", railLabelX, topY + cardH * 0.40f, 0.0175f, 0xFFFFFFFF, 2);
    drawRect(railDotX - 0.002f, topY + cardH * 0.415f, 0.009f, 0.019f, 0xFFFFFFFF);

    drawShadowText("SOB DEMANDA", railLabelX, topY + cardH - 0.025f, 0.0155f, 0xE6EBF5CC, 2);
    drawRect(railDotX, topY + cardH - 0.018f, 0.0052f, 0.0052f * aspect, 0xFFFFFF88);

    // Seta '<'
    drawShadowText("<", x0 - 0.015f, topY + cardH * 0.39f, 0.022f, 0xFFFFFFE6, 1);

    // Somente as 2 radios novas lado a lado
    const int stations[2] = {STATION_CLASSICS, STATION_TOPS};
    const float xs[2] = {x0, x1};
    const int texs[2] = {g_texClassics, g_texTops};
    const uint32_t fallbackCols[2] = {0xD62E88EE, 0x1DB954EE};

    for (int i = 0; i < 2; ++i) {
        bool isSelected = (active == stations[i]);
        float x = xs[i];
        float opacity = isSelected ? 1.0f : 0.70f;

        if (isSelected) {
            float b = 0.0028f;
            float bh = b * aspect;
            drawRect(x - b, topY - bh, cardW + b * 2.0f, cardH + bh * 2.0f, 0xFFFFFFFF);
        }

        if (texs[i] >= 0) {
            drawImage(texs[i], x, topY, cardW, cardH, opacity);
        } else {
            drawRect(x, topY, cardW, cardH, fallbackCols[i]);
            drawShadowText(stationNameUtf8(stations[i]), x + cardW * 0.5f, topY + cardH * 0.42f, 0.015f, 0xFFFFFFFF, 1);
        }
    }

    // Seta '>' e [X] DESLIGAR
    drawShadowText(">", rowRight + 0.014f, topY + cardH * 0.39f, 0.022f, 0xFFFFFFE6, 1);
    drawRect(rowRight + 0.026f, topY + cardH * 0.415f, 0.0115f, 0.0115f * aspect, 0xFFFFFFFF);
    drawText("X", rowRight + 0.0318f, topY + cardH * 0.420f, 0.014f, 0x101218FF, 1);
    drawShadowText("DESLIGAR", rowRight + 0.044f, topY + cardH * 0.415f, 0.016f, 0xFFFFFFFF, 0);

    // Barra [L1] ---●--- [R1] logo abaixo das 2 radios
    float barY = topY + cardH + 0.014f;
    drawRect(0.415f, barY, 0.018f, 0.017f, 0xFFFFFFFF);
    drawText("L1", 0.424f, barY + 0.001f, 0.014f, 0x11131AFF, 1);

    drawRect(0.442f, barY + 0.007f, 0.116f, 0.003f, 0xFFFFFF66);
    float thumbX = (active == STATION_CLASSICS) ? 0.456f : (0.558f - 0.032f);
    drawRect(thumbX, barY + 0.006f, 0.032f, 0.005f, 0xFFFFFFFF);

    drawRect(0.567f, barY, 0.018f, 0.017f, 0xFFFFFFFF);
    drawText("R1", 0.576f, barY + 0.001f, 0.014f, 0x11131AFF, 1);

    // Nome da estacao e musica atual centralizados sem caixa escura
    drawShadowText(stationNameUtf8(active), centerX, barY + 0.024f, 0.021f, 0xFFFFFFFF, 1);
    std::string sub = vice_radio::truncateUtf8Ellipsis(currentSubtitleUtf8(active), 42);
    drawShadowText(sub.c_str(), centerX, barY + 0.049f, 0.0165f, 0xE8EEF8FF, 1);

    if (open) {
        char hints[128]{};
        std::snprintf(hints, sizeof(hints),
                      "[<-/->] Radio   [N/B] Faixa   [Cima/Baixo] Vol %d%%   [P] Pause   [X] Desligar",
                      g_volume.load());
        drawShadowText(hints, centerX, barY + 0.072f, 0.013f, 0xDCE3F0EE, 1);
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

    keyboardHandlerRegister(onKeyboard);
    showNotification("Vice Radio carregado [F6]");

    bool prevInVeh = false;
    bool prevAudible = true;
    int prevAppliedStation = -1;
    uint64_t lastMp3Seq = 0;
    ULONGLONG enteredVehAtMs = 0;

    while (g_running.load()) {
        Ped playerPed = PLAYER::PLAYER_PED_ID();
        bool inVeh = (playerPed.valid() && PED::IS_PED_IN_ANY_VEHICLE(playerPed, FALSE, FALSE, FALSE) != 0);
        g_inVehicle.store(inVeh);

        if (!inVeh && g_carouselOpen.load()) {
            g_carouselOpen.store(false);
            g_carouselUntilMs = 0;
        }
        if (g_carouselOpen.load()) {
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV);
        }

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
        if (inVeh) {
            Entity curVeh = PED::GET_VEHICLE_PED_IS_USING(playerPed, FALSE);
            if (curVeh.valid() && ENTITY::DOES_ENTITY_EXIST(curVeh)) {
                g_radioVehicle = curVeh;
                g_hasRadioVehicle = true;
                Vector3 vp = ENTITY::GET_ENTITY_COORDS(curVeh, TRUE);
                g_lastVehPos = {vp.x, vp.y, vp.z};
                vehAlive = true;
            }
            if (!prevInVeh) {
                enteredVehAtMs = GetTickCount64();
                g_lastNativeStationIdx = AUDIO::GET_PLAYER_RADIO_STATION_INDEX();
            } else if (g_autoYieldNative.load() && !g_carouselOpen.load() &&
                       (GetTickCount64() - enteredVehAtMs > 3500)) {
                int nativeIdx = AUDIO::GET_PLAYER_RADIO_STATION_INDEX();
                bool validIdxChanged = (g_lastNativeStationIdx >= 0 && g_lastNativeStationIdx != 255 &&
                                        nativeIdx >= 0 && nativeIdx != 255 &&
                                        nativeIdx != g_lastNativeStationIdx);
                g_lastNativeStationIdx = nativeIdx;
                if (validIdxChanged && (g_station.load() == STATION_CLASSICS || g_station.load() == STATION_TOPS)) {
                    selectStation(STATION_OFF, false);
                }
            }
        } else if (g_hasRadioVehicle && g_radioVehicle.valid()) {
            if (ENTITY::DOES_ENTITY_EXIST(g_radioVehicle) && !ENTITY::IS_ENTITY_DEAD(g_radioVehicle)) {
                Vector3 vp = ENTITY::GET_ENTITY_COORDS(g_radioVehicle, TRUE);
                g_lastVehPos = {vp.x, vp.y, vp.z};
                vehAlive = true;
            } else {
                g_hasRadioVehicle = false;
                g_radioVehicle = Entity{};
            }
        }

        if (inVeh && !prevInVeh) {
            g_reqApplyState.store(true);
            int st = g_station.load();
            if (st == STATION_CLASSICS || st == STATION_TOPS) {
                triggerCarouselFlash(3200);
            }
        }

        vice_radio::SpatialParams sp = vice_radio::computeSpatialParams(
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

        int stNow = g_station.load();
        if (g_reqApplyState.exchange(false) || (sp.audible != prevAudible) || (stNow != prevAppliedStation)) {
            applyStationPlayback(sp.audible);
            prevAudible = sp.audible;
            prevAppliedStation = stNow;
        }
        prevInVeh = inVeh;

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

        uint64_t seq = g_mp3.trackChangeSeq();
        if (seq != lastMp3Seq) {
            lastMp3Seq = seq;
            if (g_station.load() == STATION_CLASSICS && sp.audible) {
                triggerCarouselFlash(2800);
            }
        }

        drawCarouselHud();
        WAIT(0);
    }

    keyboardHandlerUnregister(onKeyboard);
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
        keyboardHandlerUnregister(onKeyboard);
        g_mp3.shutdown();
        g_spotify.shutdown();
        scriptUnregister(hModule);
    }
    return TRUE;
}
