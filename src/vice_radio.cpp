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
#include <mutex>
#include <string>
#include <vector>

#include "../sdk/inc/main.h"
#include "../sdk/inc/types.h"
#include "../sdk/inc/natives.h"

#include "spatial_audio.h"
#include "mp3_station.h"
#include "spotify_direct.h"

namespace {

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
    float phoneIconX = 0.875f;
    float phoneIconY = 0.765f;
    float phoneIconSize = 0.028f;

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
std::atomic<bool> g_phoneAppOpen{false};
std::atomic<bool> g_nativePhoneOpen{false};
std::atomic<int> g_tab{TAB_MP3};
std::atomic<int> g_source{SOURCE_NONE};
std::atomic<int> g_volume{80};
std::atomic<bool> g_shuffle{false};
std::atomic<bool> g_showNowPlaying{true};
std::atomic<float> g_phoneIconX{0.875f};
std::atomic<float> g_phoneIconY{0.765f};
std::atomic<float> g_phoneIconSize{0.028f};

// Script-thread UI state & pending input actions
std::atomic<int> g_cursor{0};
std::atomic<int> g_scroll{0};
std::atomic<int> g_reqMoveCursor{0};
std::atomic<bool> g_reqPlaySelected{false};
std::atomic<bool> g_reqTogglePause{false};
std::atomic<bool> g_reqStop{false};
std::atomic<bool> g_reqNext{false};
std::atomic<bool> g_reqPrev{false};
std::atomic<bool> g_reqRescan{false};
std::atomic<bool> g_reqShuffleToggle{false};

ULONGLONG g_toastUntilMs = 0;
ULONGLONG g_calibHudUntilMs = 0;

// Square PNG icons loaded via ViceHook
int g_texMp3 = -1;
int g_texSpotify = -1;
int g_texPhoneApp = -1;
bool g_texturesLoaded = false;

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
    if (getIniString("vice_radio", "phone_icon_x", "", g_iniPath.c_str()).empty()) {
        WritePrivateProfileStringA("vice_radio", "phone_icon_x", "0.875", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "phone_icon_y", "0.765", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "phone_icon_size", "0.028", g_iniPath.c_str());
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

    std::string ixStr = getIniString("vice_radio", "phone_icon_x", "0.875", g_iniPath.c_str());
    std::string iyStr = getIniString("vice_radio", "phone_icon_y", "0.765", g_iniPath.c_str());
    std::string isStr = getIniString("vice_radio", "phone_icon_size", "0.028", g_iniPath.c_str());
    g_cfg.phoneIconX = std::clamp(static_cast<float>(std::atof(ixStr.c_str())), 0.50f, 0.98f);
    g_cfg.phoneIconY = std::clamp(static_cast<float>(std::atof(iyStr.c_str())), 0.15f, 0.95f);
    g_cfg.phoneIconSize = std::clamp(static_cast<float>(std::atof(isStr.c_str())), 0.015f, 0.070f);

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
    g_showNowPlaying.store(g_cfg.showNowPlaying);
    g_phoneIconX.store(g_cfg.phoneIconX);
    g_phoneIconY.store(g_cfg.phoneIconY);
    g_phoneIconSize.store(g_cfg.phoneIconSize);
}

void saveConfig() {
    if (g_iniPath.empty()) return;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_tab.load());
    WritePrivateProfileStringA("vice_radio", "active_tab", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", g_volume.load());
    WritePrivateProfileStringA("vice_radio", "volume", buf, g_iniPath.c_str());

    WritePrivateProfileStringA("vice_radio", "shuffle", g_shuffle.load() ? "1" : "0", g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "show_now_playing", g_showNowPlaying.load() ? "1" : "0", g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.4f", g_phoneIconX.load());
    WritePrivateProfileStringA("vice_radio", "phone_icon_x", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.4f", g_phoneIconY.load());
    WritePrivateProfileStringA("vice_radio", "phone_icon_y", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.4f", g_phoneIconSize.load());
    WritePrivateProfileStringA("vice_radio", "phone_icon_size", buf, g_iniPath.c_str());
}

void loadAppTextures() {
    if (g_texturesLoaded) return;
    g_texturesLoaded = true;
    const char* mp3Rel = "radio_icons\\vice_classics.png";
    const char* spRel = "radio_icons\\vice_tops.png";
    const char* appRel = "radio_icons\\vice_music_app.png";

    g_texMp3 = createTexture((g_baseDir + mp3Rel).c_str());
    if (g_texMp3 < 0) g_texMp3 = createTexture(mp3Rel);

    g_texSpotify = createTexture((g_baseDir + spRel).c_str());
    if (g_texSpotify < 0) g_texSpotify = createTexture(spRel);

    g_texPhoneApp = createTexture((g_baseDir + appRel).c_str());
    if (g_texPhoneApp < 0) g_texPhoneApp = createTexture(appRel);
    if (g_texPhoneApp < 0) g_texPhoneApp = g_texMp3;
}

void triggerNowPlayingToast(DWORD ms = 3200) {
    if (g_showNowPlaying.load() && !g_phoneAppOpen.load()) {
        g_toastUntilMs = GetTickCount64() + ms;
    }
}

void switchTab(int newTab) {
    newTab = ((newTab % TAB_COUNT) + TAB_COUNT) % TAB_COUNT;
    if (newTab != g_tab.load()) {
        g_tab.store(newTab);
        g_cursor.store(0);
        g_scroll.store(0);
        saveConfig();
        if (newTab == TAB_SPOTIFY) {
            g_spotify.ensurePlaylistPrefetched();
        }
    }
}

bool isCurrentSourcePlaying() {
    int src = g_source.load();
    if (src == SOURCE_MP3) return g_mp3.isPlaying();
    if (src == SOURCE_SPOTIFY) return g_spotify.isPlaying();
    return false;
}

bool isCurrentSourcePaused() {
    int src = g_source.load();
    if (src == SOURCE_MP3) return g_mp3.isPaused();
    if (src == SOURCE_SPOTIFY) return g_spotify.isPaused();
    return false;
}

std::string activeTrackDisplay() {
    int src = g_source.load();
    if (src == SOURCE_MP3) return g_mp3.currentTrackLabel();
    if (src == SOURCE_SPOTIFY) return g_spotify.currentTrackLabel();
    if (g_tab.load() == TAB_SPOTIFY) {
        return "Escolha uma musica do Spotify para tocar";
    }
    return (g_mp3.trackCount() > 0)
               ? "Escolha uma musica MP3 e aperte [Enter]"
               : "Coloque arquivos .mp3 em mods\\musics\\";
}

void openPhoneApp() {
    g_phoneAppOpen.store(true);
    g_toastUntilMs = 0;
    if (g_tab.load() == TAB_SPOTIFY) {
        g_spotify.ensurePlaylistPrefetched();
    }
}

void onKeyboard(DWORD key,
                WORD /*repeats*/,
                BYTE /*scanCode*/,
                BOOL /*isExtended*/,
                BOOL isWithAlt,
                BOOL wasDownBefore,
                BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;

    if (key == VK_F6) {
        if (g_phoneAppOpen.load()) {
            g_phoneAppOpen.store(false);
        } else {
            openPhoneApp();
        }
        return;
    }

    if (key == VK_F7) {
        g_reqTogglePause.store(true);
        return;
    }

    // Direct phone launcher + live Alt+Arrows/Alt++/- grid position calibration when native phone is open
    if (!g_phoneAppOpen.load()) {
        if (g_nativePhoneOpen.load()) {
            if (isWithAlt) {
                bool adjusted = true;
                float step = 0.002f;
                switch (key) {
                    case VK_LEFT:
                        g_phoneIconX.store(std::clamp(g_phoneIconX.load() - step, 0.50f, 0.98f));
                        break;
                    case VK_RIGHT:
                        g_phoneIconX.store(std::clamp(g_phoneIconX.load() + step, 0.50f, 0.98f));
                        break;
                    case VK_UP:
                        g_phoneIconY.store(std::clamp(g_phoneIconY.load() - step, 0.15f, 0.95f));
                        break;
                    case VK_DOWN:
                        g_phoneIconY.store(std::clamp(g_phoneIconY.load() + step, 0.15f, 0.95f));
                        break;
                    case VK_OEM_PLUS:
                    case VK_ADD:
                        g_phoneIconSize.store(std::clamp(g_phoneIconSize.load() + 0.001f, 0.015f, 0.070f));
                        break;
                    case VK_OEM_MINUS:
                    case VK_SUBTRACT:
                        g_phoneIconSize.store(std::clamp(g_phoneIconSize.load() - 0.001f, 0.015f, 0.070f));
                        break;
                    default:
                        adjusted = false;
                        break;
                }
                if (adjusted) {
                    g_calibHudUntilMs = GetTickCount64() + 2600;
                    saveConfig();
                    return;
                }
            }
            if (key == 'M' || key == VK_GAMEPAD_Y) {
                openPhoneApp();
            }
        }
        return;
    }

    switch (key) {
        case VK_ESCAPE:
        case VK_BACK:
        case VK_GAMEPAD_B:
            g_phoneAppOpen.store(false);
            break;

        case VK_UP:
        case VK_GAMEPAD_DPAD_UP:
            g_reqMoveCursor.store(g_reqMoveCursor.load() - 1);
            break;

        case VK_DOWN:
        case VK_GAMEPAD_DPAD_DOWN:
            g_reqMoveCursor.store(g_reqMoveCursor.load() + 1);
            break;

        case VK_PRIOR:  // PageUp inside list
            g_reqMoveCursor.store(g_reqMoveCursor.load() - 5);
            break;

        case VK_NEXT:  // PageDown inside list
            g_reqMoveCursor.store(g_reqMoveCursor.load() + 5);
            break;

        case VK_LEFT:
        case VK_GAMEPAD_LEFT_SHOULDER:
        case VK_GAMEPAD_DPAD_LEFT:
            switchTab(g_tab.load() - 1);
            break;

        case VK_RIGHT:
        case VK_TAB:
        case VK_GAMEPAD_RIGHT_SHOULDER:
        case VK_GAMEPAD_DPAD_RIGHT:
            switchTab(g_tab.load() + 1);
            break;

        case VK_RETURN:
        case VK_SPACE:
        case VK_GAMEPAD_A:
            g_reqPlaySelected.store(true);
            break;

        case 'P':
            g_reqTogglePause.store(true);
            break;

        case 'X':
        case VK_DELETE:
        case VK_GAMEPAD_X:
            g_reqStop.store(true);
            break;

        case 'N':
        case VK_OEM_6:  // ']'
            g_reqNext.store(true);
            break;

        case 'B':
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

        case 'S':
            g_reqShuffleToggle.store(true);
            break;

        case 'R':
            g_reqRescan.store(true);
            break;

        default:
            break;
    }
}

void drawPhoneGridIcon(float aspect) {
    float iconW = g_phoneIconSize.load();
    float iconH = iconW * aspect;
    float ix = g_phoneIconX.load();
    float iy = g_phoneIconY.load();

    // True circular icon blended directly inside the GTA VI phone icon grid
    if (g_texPhoneApp >= 0) {
        drawImage(g_texPhoneApp, ix, iy, iconW, iconH, 1.0f);
    } else {
        drawRect(ix, iy, iconW, iconH, 0xE63992FF);
        drawText("M", ix + iconW * 0.5f, iy + iconH * 0.30f, iconH * 0.45f, 0xFFFFFFFF, 1);
    }

    // Notification/status dot matching native phone badge position (top-left of circle)
    if (isCurrentSourcePlaying()) {
        float dotW = iconW * 0.22f;
        float dotH = dotW * aspect;
        drawRect(ix + iconW * 0.08f, iy + iconH * 0.06f, dotW, dotH, 0x1DB954FF);
    }

    // Compact dark pill label directly below icon (mirrors GTA VI's "WhatUp" focused pill)
    const char* lbl = "Vice Music [M]";
    float pillW = std::max(iconW * 2.15f, 0.056f);
    float pillH = 0.019f;
    float px = ix + iconW * 0.5f - pillW * 0.5f;
    float py = iy + iconH + 0.004f;
    drawRect(px, py, pillW, pillH, 0x181B26D4);
    drawText(lbl, ix + iconW * 0.5f, py + 0.002f, 0.0115f, 0xF0F4FFFF, 1);

    if (GetTickCount64() < g_calibHudUntilMs) {
        char cal[64]{};
        std::snprintf(cal, sizeof(cal), "Icone X=%.3f Y=%.3f Tam=%.3f", ix, iy, iconW);
        drawRect(ix - 0.035f, iy - 0.025f, 0.130f, 0.020f, 0x0B0E16E8);
        drawText(cal, ix + 0.030f, iy - 0.022f, 0.011f, 0x7CFFADFF, 1);
    }
}

void pollPhoneIconMouseClick(float aspect) {
    static bool s_prevDown = false;
    bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    bool justClicked = down && !s_prevDown;
    s_prevDown = down;
    if (!justClicked) return;

    HWND fg = GetForegroundWindow();
    if (!fg) return;
    RECT rc{};
    if (!GetClientRect(fg, &rc) || rc.right <= 0 || rc.bottom <= 0) return;

    POINT pt{};
    if (!GetCursorPos(&pt) || !ScreenToClient(fg, &pt)) return;
    float nx = static_cast<float>(pt.x) / static_cast<float>(rc.right);
    float ny = static_cast<float>(pt.y) / static_cast<float>(rc.bottom);

    float iw = g_phoneIconSize.load();
    float ih = iw * aspect;
    float ix = g_phoneIconX.load();
    float iy = g_phoneIconY.load();
    if (nx >= ix && nx <= (ix + iw) && ny >= iy && ny <= (iy + ih)) {
        openPhoneApp();
    }
}

void drawNowPlayingToast(float aspect) {
    if (g_phoneAppOpen.load()) return;
    if (GetTickCount64() >= g_toastUntilMs) return;
    if (!isCurrentSourcePlaying()) return;

    const float tx = 0.760f;
    const float ty = 0.875f;
    const float tw = 0.215f;
    const float th = 0.064f;
    int src = g_source.load();
    uint32_t accent = (src == SOURCE_SPOTIFY) ? 0x1DB954FF : 0xF24799FF;

    drawRect(tx, ty, tw, th, 0x0D0F18EA);
    drawRect(tx, ty, 0.003f, th, accent);

    int tex = (src == SOURCE_SPOTIFY) ? g_texSpotify : g_texMp3;
    float iconW = 0.028f;
    float iconH = iconW * aspect;
    if (tex >= 0) {
        drawImage(tex, tx + 0.008f, ty + (th - iconH) * 0.5f, iconW, iconH, 1.0f);
    }

    drawText(src == SOURCE_SPOTIFY ? "VICE MUSIC • SPOTIFY" : "VICE MUSIC • MP3",
             tx + 0.042f, ty + 0.011f, 0.0135f, accent, 0);
    std::string song = vice_radio::truncateUtf8Ellipsis(activeTrackDisplay(), 26);
    drawText(song.c_str(), tx + 0.042f, ty + 0.033f, 0.0145f, 0xFFFFFFFF, 0);
}

void drawSmartphoneApp(float aspect, const std::vector<std::string>& tracks, int playingIdx) {
    const float px = 0.760f;
    const float py = 0.295f;
    const float pw = 0.215f;
    const float ph = 0.645f;

    int tab = g_tab.load();
    uint32_t accent = (tab == TAB_SPOTIFY) ? 0x1DB954FF : 0xF24799FF;
    uint32_t accentSoft = (tab == TAB_SPOTIFY) ? 0x1DB95440 : 0xF2479940;

    // Smartphone metallic outer chassis + OLED screen
    drawRect(px - 0.004f, py - 0.006f, pw + 0.008f, ph + 0.012f, 0x2B3040F2);
    drawRect(px, py, pw, ph, 0x0C0E16F7);
    // Top speaker notch
    drawRect(px + pw * 0.37f, py + 0.006f, pw * 0.26f, 0.005f, 0x222634FF);

    // Phone status bar: GTA VI in-game clock + 5G + battery
    int hh = CLOCK::GET_CLOCK_HOURS();
    int mm = CLOCK::GET_CLOCK_MINUTES();
    char clockStr[24]{};
    std::snprintf(clockStr, sizeof(clockStr), "%02d:%02d", hh, mm);
    drawText(clockStr, px + 0.012f, py + 0.016f, 0.014f, 0xE6EBF5FF, 0);
    drawText("5G", px + pw - 0.038f, py + 0.016f, 0.013f, 0x9DE6B8FF, 2);
    drawRect(px + pw - 0.030f, py + 0.018f, 0.018f, 0.010f, 0xFFFFFFFF);
    drawRect(px + pw - 0.028f, py + 0.020f, 0.014f, 0.006f, 0x38D978FF);

    // App Header
    drawText("VICE MUSIC", px + 0.012f, py + 0.039f, 0.021f, 0xFFFFFFFF, 0);
    bool playing = isCurrentSourcePlaying();
    bool paused = isCurrentSourcePaused();
    const char* stTxt = playing ? "TOCANDO" : (paused ? "PAUSADO" : "PARADO");
    uint32_t stCol = playing ? 0x39E58CFF : (paused ? 0xFFCC4DFF : 0x8F98AAFF);
    drawText(stTxt, px + pw - 0.012f, py + 0.043f, 0.0135f, stCol, 2);

    // Two Tabs: MP3 (Local) | SPOTIFY
    float tabY = py + 0.072f;
    float tabH = 0.032f;
    float halfW = (pw - 0.024f) * 0.5f;
    drawRect(px + 0.010f, tabY, halfW, tabH, (tab == TAB_MP3) ? 0xF24799EE : 0x1A1E2BFF);
    drawText("MP3 (Local)", px + 0.010f + halfW * 0.5f, tabY + 0.007f, 0.014f,
             (tab == TAB_MP3) ? 0xFFFFFFFF : 0x99A2B4FF, 1);

    drawRect(px + 0.014f + halfW, tabY, halfW, tabH, (tab == TAB_SPOTIFY) ? 0x1DB954EE : 0x1A1E2BFF);
    drawText("SPOTIFY", px + 0.014f + halfW * 1.5f, tabY + 0.007f, 0.014f,
             (tab == TAB_SPOTIFY) ? 0x0A140EFF : 0x99A2B4FF, 1);

    // Now Playing Card inside phone
    float cardY = tabY + tabH + 0.010f;
    float cardH = 0.088f;
    drawRect(px + 0.010f, cardY, pw - 0.020f, cardH, 0x161926EE);
    drawRect(px + 0.010f, cardY, 0.003f, cardH, accent);

    int src = g_source.load();
    int tex = (src == SOURCE_SPOTIFY || (src == SOURCE_NONE && tab == TAB_SPOTIFY)) ? g_texSpotify : g_texMp3;
    float artW = 0.038f;
    float artH = artW * aspect;
    if (tex >= 0) {
        drawImage(tex, px + 0.018f, cardY + (cardH - artH) * 0.5f, artW, artH, 1.0f);
    } else {
        drawRect(px + 0.018f, cardY + (cardH - artH) * 0.5f, artW, artH, accent);
    }

    std::string nowLabel = vice_radio::truncateUtf8Ellipsis(activeTrackDisplay(), 24);
    drawText(nowLabel.c_str(), px + 0.062f, cardY + 0.012f, 0.0145f, 0xFFFFFFFF, 0);

    // Volume + Shuffle row inside Now Playing card
    int vol = g_volume.load();
    char volTxt[48]{};
    std::snprintf(volTxt, sizeof(volTxt), "Vol %d%%   |   Aleat: %s", vol, g_shuffle.load() ? "ON" : "OFF");
    drawText(volTxt, px + 0.062f, cardY + 0.038f, 0.0125f, 0xB8C2D6EE, 0);

    float barX = px + 0.062f;
    float barY = cardY + 0.062f;
    float barW = pw - 0.078f;
    drawRect(barX, barY, barW, 0.006f, 0x2A3042FF);
    drawRect(barX, barY, barW * (static_cast<float>(vol) / 100.0f), 0.006f, accent);

    // Track Picker List Header
    float listHeaderY = cardY + cardH + 0.010f;
    char countBuf[64]{};
    if (tab == TAB_MP3) {
        std::snprintf(countBuf, sizeof(countBuf), "MUSICAS MP3 (%zu)", tracks.size());
    } else {
        std::snprintf(countBuf, sizeof(countBuf), "%s (%zu)",
                      g_spotify.usingPremiumSdk() ? "SPOTIFY PREMIUM" : "PLAYLIST SPOTIFY",
                      tracks.size());
    }
    drawText(countBuf, px + 0.012f, listHeaderY, 0.013f, 0x99A3B8FF, 0);

    // Scrollable Song Picker Rows (up to 8 visible rows)
    const float listTop = listHeaderY + 0.022f;
    const float rowH = 0.042f;
    const float rowGap = 0.004f;
    constexpr int kVisibleRows = 8;

    int cur = g_cursor.load();
    int scr = g_scroll.load();
    int total = static_cast<int>(tracks.size());

    if (total == 0) {
        float boxH = rowH * 3.0f;
        drawRect(px + 0.010f, listTop, pw - 0.020f, boxH, 0x141724EE);
        const char* line1 = (tab == TAB_MP3) ? "Nenhum .mp3 em mods\\musics\\" : "Carregando playlist Spotify...";
        const char* line2 = (tab == TAB_MP3) ? "Copie musicas .mp3 para la e aperte [R]" : "Verifique conexao ou aperte [R]";
        drawText(line1, px + pw * 0.5f, listTop + 0.036f, 0.014f, 0xFFFFFFFF, 1);
        drawText(line2, px + pw * 0.5f, listTop + 0.064f, 0.012f, 0x99A3B8FF, 1);
    } else {
        int showCount = std::min(kVisibleRows, total - scr);
        for (int r = 0; r < showCount; ++r) {
            int idx = scr + r;
            float ry = listTop + static_cast<float>(r) * (rowH + rowGap);
            bool isCursor = (idx == cur);
            bool isTrackPlaying = (idx == playingIdx) &&
                                  ((tab == TAB_MP3 && src == SOURCE_MP3) ||
                                   (tab == TAB_SPOTIFY && src == SOURCE_SPOTIFY));

            uint32_t rowBg = isCursor ? accentSoft : (isTrackPlaying ? 0x1A2636EE : 0x131622EE);
            drawRect(px + 0.010f, ry, pw - 0.028f, rowH, rowBg);
            if (isCursor) {
                drawRect(px + 0.010f, ry, 0.003f, rowH, accent);
            }

            char rowBuf[96]{};
            std::string trimmed = vice_radio::truncateUtf8Ellipsis(tracks[idx], 25);
            std::snprintf(rowBuf, sizeof(rowBuf), "%s%02d. %s",
                          isTrackPlaying ? "> " : "", idx + 1, trimmed.c_str());
            uint32_t txtCol = isCursor ? 0xFFFFFFFF : (isTrackPlaying ? 0x7CFFADFF : 0xD2D8E6EE);
            drawText(rowBuf, px + 0.018f, ry + 0.011f, 0.0135f, txtCol, 0);
        }

        // Scrollbar on right edge of song list
        if (total > kVisibleRows) {
            float sbX = px + pw - 0.014f;
            float sbH = static_cast<float>(kVisibleRows) * (rowH + rowGap) - rowGap;
            drawRect(sbX, listTop, 0.004f, sbH, 0x242938FF);
            float fracH = std::max(0.12f, static_cast<float>(kVisibleRows) / static_cast<float>(total));
            float thumbH = sbH * fracH;
            float maxScr = static_cast<float>(total - kVisibleRows);
            float thumbY = listTop + (static_cast<float>(scr) / maxScr) * (sbH - thumbH);
            drawRect(sbX, thumbY, 0.004f, thumbH, accent);
        }
    }

    // Compact Controls Footer inside phone bottom
    float footY = py + ph - 0.052f;
    drawRect(px + 0.008f, footY - 0.004f, pw - 0.016f, 0.0015f, 0xFFFFFF22);
    drawText("[Enter] Tocar  [P] Pause  [X] Parar  [R] Atualiz.",
             px + pw * 0.5f, footY + 0.002f, 0.0118f, 0xC6D0E2EE, 1);
    drawText("[<-/->] Aba  [+/-] Vol  [S] Aleat  [Esc/F6] Minimizar",
             px + pw * 0.5f, footY + 0.022f, 0.0118f, 0x99A4B8DD, 1);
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

    {
        char msg[192]{};
        std::snprintf(msg, sizeof(msg),
                      "Vice Music carregado | [F6] App Celular | [F7] Play/Pause | MP3: %zu",
                      g_mp3.trackCount());
        showNotification(msg);
    }

    uint64_t lastMp3Seq = 0;

    while (g_running.load()) {
        if (g_phoneAppOpen.load()) {
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV);
        }

        Ped playerPed = PLAYER::PLAYER_PED_ID();
        bool nativePhone = (playerPed.valid() && PED::IS_PED_RUNNING_MOBILE_PHONE_TASK(playerPed, FALSE) != 0);
        g_nativePhoneOpen.store(nativePhone);

        // Personal headphone playback: clear stereo everywhere with the character
        float vol01 = static_cast<float>(g_volume.load()) / 100.0f;
        g_mp3.setVolume01(vol01);
        g_spotify.setVolume01(vol01);

        int tab = g_tab.load();
        std::vector<std::string> tracks = (tab == TAB_MP3) ? g_mp3.getTrackLabels() : g_spotify.getTrackLabels();
        int totalTracks = static_cast<int>(tracks.size());

        // Clamp cursor & handle scrolling
        int move = g_reqMoveCursor.exchange(0);
        int cur = g_cursor.load();
        if (totalTracks > 0) {
            if (move != 0) {
                cur = ((cur + move) % totalTracks + totalTracks) % totalTracks;
            } else {
                cur = std::clamp(cur, 0, totalTracks - 1);
            }
        } else {
            cur = 0;
        }
        g_cursor.store(cur);

        constexpr int kVisibleRows = 8;
        int scr = g_scroll.load();
        if (totalTracks <= kVisibleRows) {
            scr = 0;
        } else {
            if (cur < scr) scr = cur;
            if (cur >= scr + kVisibleRows) scr = cur - kVisibleRows + 1;
            scr = std::clamp(scr, 0, totalTracks - kVisibleRows);
        }
        g_scroll.store(scr);

        // Handle explicit play-selected song from the phone list
        if (g_reqPlaySelected.exchange(false)) {
            if (tab == TAB_MP3) {
                if (totalTracks > 0) {
                    g_spotify.pause();
                    g_mp3.playTrackByIndex(static_cast<size_t>(cur));
                    g_source.store(SOURCE_MP3);
                    triggerNowPlayingToast();
                } else {
                    g_mp3.rescan();
                }
            } else {
                g_mp3.pause();
                if (g_spotify.usingPremiumSdk()) {
                    g_spotify.play();
                } else if (totalTracks > 0) {
                    g_spotify.playTrackByIndex(static_cast<size_t>(cur));
                } else {
                    g_spotify.ensurePlaylistPrefetched();
                }
                g_source.store(SOURCE_SPOTIFY);
                triggerNowPlayingToast();
            }
        }

        if (g_reqTogglePause.exchange(false)) {
            int src = g_source.load();
            if (src == SOURCE_MP3) {
                g_mp3.togglePlayPause();
            } else if (src == SOURCE_SPOTIFY) {
                g_spotify.togglePlayPause();
            } else {
                // Quick-start current tab if nothing playing yet
                g_reqPlaySelected.store(true);
            }
        }

        if (g_reqStop.exchange(false)) {
            g_mp3.stop();
            g_spotify.stop();
            g_source.store(SOURCE_NONE);
        }

        if (g_reqNext.exchange(false)) {
            int src = g_source.load();
            if (src == SOURCE_MP3) {
                g_mp3.next();
                triggerNowPlayingToast();
            } else if (src == SOURCE_SPOTIFY) {
                g_spotify.next();
                triggerNowPlayingToast();
            }
        }

        if (g_reqPrev.exchange(false)) {
            int src = g_source.load();
            if (src == SOURCE_MP3) {
                g_mp3.prev();
                triggerNowPlayingToast();
            } else if (src == SOURCE_SPOTIFY) {
                g_spotify.prev();
                triggerNowPlayingToast();
            }
        }

        if (g_reqShuffleToggle.exchange(false)) {
            bool ns = !g_shuffle.load();
            g_shuffle.store(ns);
            g_mp3.setShuffle(ns);
            g_spotify.setShuffle(ns);
            saveConfig();
        }

        if (g_reqRescan.exchange(false)) {
            g_mp3.rescan();
            g_spotify.rescan();
            showNotification("Vice Music: musicas atualizadas!");
        }

        g_mp3.tick();
        g_spotify.tick();

        uint64_t seq = g_mp3.trackChangeSeq();
        if (seq != lastMp3Seq) {
            lastMp3Seq = seq;
            if (g_source.load() == SOURCE_MP3 && g_mp3.isPlaying()) {
                triggerNowPlayingToast();
            }
        }

        loadAppTextures();
        int scrW = GetSystemMetrics(SM_CXSCREEN);
        int scrH = GetSystemMetrics(SM_CYSCREEN);
        float aspect = (scrH > 0 && scrW > 0) ? (static_cast<float>(scrW) / static_cast<float>(scrH)) : (16.0f / 9.0f);

        if (g_phoneAppOpen.load()) {
            int playingIdx = (tab == TAB_MP3) ? g_mp3.currentTrackIndex() : g_spotify.currentTrackIndex();
            drawSmartphoneApp(aspect, tracks, playingIdx);
        } else {
            if (nativePhone) {
                pollPhoneIconMouseClick(aspect);
                drawPhoneGridIcon(aspect);
            }
            drawNowPlayingToast(aspect);
        }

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
