#include <windows.h>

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

#include "mp3_station.h"
#include "spotify_station.h"

namespace {

enum RadioStation : int {
    STATION_OFF = 0,
    STATION_CLASSICS = 1,  // Vice Classics (.mp3 in mods\musics\)
    STATION_TOPS = 2,      // Vice Tops (Spotify)
    STATION_COUNT = 3,
};

struct RadioConfig {
    int station = STATION_OFF;
    int volume = 75;
    bool shuffle = true;
    bool onlyInVehicle = true;
    bool showBanner = true;
    std::string spotifyUri;
    std::string spotifyToken;
};

HMODULE g_module = nullptr;
std::string g_baseDir;
std::string g_iniPath;
std::wstring g_musicsDir;
RadioConfig g_cfg{};

vice_radio::Mp3Station g_mp3;
vice_radio::SpotifyStation g_spotify;

std::atomic<bool> g_running{false};
std::atomic<bool> g_menuOpen{false};
std::atomic<int> g_station{STATION_OFF};
std::atomic<int> g_volume{75};
std::atomic<bool> g_shuffle{true};
std::atomic<bool> g_onlyInVehicle{true};
std::atomic<bool> g_showBanner{true};
std::atomic<bool> g_inVehicle{false};

std::atomic<bool> g_reqApplyState{true};
std::atomic<bool> g_reqTogglePlay{false};
std::atomic<bool> g_reqNext{false};
std::atomic<bool> g_reqPrev{false};
std::atomic<bool> g_reqRescan{false};
std::atomic<bool> g_reqOpenSpotify{false};

int g_menuCursor = 0;
constexpr int kMenuItems = 9;
ULONGLONG g_bannerUntilMs = 0;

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

void saveConfig() {
    if (g_iniPath.empty()) return;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_station.load());
    WritePrivateProfileStringA("vice_radio", "station", buf, g_iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", g_volume.load());
    WritePrivateProfileStringA("vice_radio", "volume", buf, g_iniPath.c_str());

    WritePrivateProfileStringA("vice_radio", "shuffle", g_shuffle.load() ? "1" : "0", g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "only_in_vehicle", g_onlyInVehicle.load() ? "1" : "0", g_iniPath.c_str());
    WritePrivateProfileStringA("vice_radio", "show_banner", g_showBanner.load() ? "1" : "0", g_iniPath.c_str());
}

void loadConfig() {
    g_cfg = RadioConfig{};
    if (g_iniPath.empty()) return;

    if (GetFileAttributesA(g_iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        saveConfig();
        WritePrivateProfileStringA("vice_radio", "spotify_uri", "", g_iniPath.c_str());
        WritePrivateProfileStringA("vice_radio", "spotify_access_token", "", g_iniPath.c_str());
    }

    g_cfg.station = std::clamp<int>(
        GetPrivateProfileIntA("vice_radio", "station", STATION_OFF, g_iniPath.c_str()), 0, STATION_COUNT - 1);
    g_cfg.volume = std::clamp<int>(
        GetPrivateProfileIntA("vice_radio", "volume", 75, g_iniPath.c_str()), 0, 100);
    g_cfg.shuffle = GetPrivateProfileIntA("vice_radio", "shuffle", 1, g_iniPath.c_str()) != 0;
    g_cfg.onlyInVehicle = GetPrivateProfileIntA("vice_radio", "only_in_vehicle", 1, g_iniPath.c_str()) != 0;
    g_cfg.showBanner = GetPrivateProfileIntA("vice_radio", "show_banner", 1, g_iniPath.c_str()) != 0;

    char uriBuf[256]{};
    GetPrivateProfileStringA("vice_radio", "spotify_uri", "", uriBuf, sizeof(uriBuf), g_iniPath.c_str());
    g_cfg.spotifyUri = vice_radio::trimUtf8(uriBuf);

    char tokBuf[512]{};
    GetPrivateProfileStringA("vice_radio", "spotify_access_token", "", tokBuf, sizeof(tokBuf), g_iniPath.c_str());
    g_cfg.spotifyToken = vice_radio::trimUtf8(tokBuf);

    g_station.store(g_cfg.station);
    g_volume.store(g_cfg.volume);
    g_shuffle.store(g_cfg.shuffle);
    g_onlyInVehicle.store(g_cfg.onlyInVehicle);
    g_showBanner.store(g_cfg.showBanner);
}

const char* stationName(int st) {
    switch (st) {
        case STATION_CLASSICS: return "VICE CLASSICS [MP3]";
        case STATION_TOPS: return "VICE TOPS [SPOTIFY]";
        default: return "RADIO OFF";
    }
}

void triggerBanner(DWORD ms = 5500) {
    g_bannerUntilMs = GetTickCount64() + ms;
}

void cycleStation() {
    int next = (g_station.load() + 1) % STATION_COUNT;
    g_station.store(next);
    saveConfig();
    g_reqApplyState.store(true);
    triggerBanner();

    char msg[64]{};
    std::snprintf(msg, sizeof(msg), "Radio: %s", stationName(next));
    showNotification(msg);
}

void adjustVolume(int delta) {
    int nv = std::clamp(g_volume.load() + delta, 0, 100);
    g_volume.store(nv);
    saveConfig();
    g_mp3.setVolume(nv);
    g_spotify.setVolume(nv);
    triggerBanner(3200);
}

void applyAudioOutputState() {
    int st = g_station.load();
    bool allowAudio = (st != STATION_OFF) && (!g_onlyInVehicle.load() || g_inVehicle.load());
    int vol = g_volume.load();

    g_mp3.setVolume(vol);
    g_spotify.setVolume(vol);

    if (allowAudio && st == STATION_CLASSICS) {
        g_spotify.setActive(false);
        g_mp3.play();
    } else if (allowAudio && st == STATION_TOPS) {
        g_mp3.pause();
        g_spotify.setActive(true);
    } else {
        g_mp3.pause();
        g_spotify.setActive(false);
    }
}

void adjustMenuItem(int item, int dir) {
    switch (item) {
        case 0: {
            int cur = g_station.load();
            int next = (cur + dir + STATION_COUNT) % STATION_COUNT;
            g_station.store(next);
            saveConfig();
            g_reqApplyState.store(true);
            triggerBanner();
            break;
        }
        case 1:
            g_reqTogglePlay.store(true);
            triggerBanner();
            break;
        case 2:
            if (dir >= 0) g_reqNext.store(true);
            else g_reqPrev.store(true);
            triggerBanner();
            break;
        case 3:
            adjustVolume(dir * 5);
            break;
        case 4: {
            bool sh = !g_shuffle.load();
            g_shuffle.store(sh);
            saveConfig();
            g_mp3.setShuffle(sh);
            break;
        }
        case 5: {
            bool oiv = !g_onlyInVehicle.load();
            g_onlyInVehicle.store(oiv);
            saveConfig();
            g_reqApplyState.store(true);
            triggerBanner();
            break;
        }
        case 6: {
            bool sb = !g_showBanner.load();
            g_showBanner.store(sb);
            saveConfig();
            break;
        }
        case 7:
            g_reqRescan.store(true);
            break;
        case 8:
            g_reqOpenSpotify.store(true);
            break;
    }
}

void drawNowPlayingBanner() {
    if (!g_showBanner.load()) return;
    int st = g_station.load();
    if (st == STATION_OFF) return;

    bool allowAudio = !g_onlyInVehicle.load() || g_inVehicle.load();
    ULONGLONG now = GetTickCount64();
    if (!g_menuOpen.load() && now > g_bannerUntilMs) return;

    float w = 0.295f;
    float h = (st == STATION_CLASSICS) ? 0.068f : 0.062f;
    float x = 0.5f - w * 0.5f;
    float y = 0.022f;

    uint32_t accent = (st == STATION_CLASSICS) ? 0xEC4899FFu : 0x1DB954FFu;
    drawRect(x, y, w, h, 0x090D18E6u);
    drawRect(x, y, w, 0.0032f, accent);

    drawText(stationName(st), x + 0.012f, y + 0.007f, 0.0160f, accent, 0);

    char rightStat[48]{};
    if (!allowAudio) {
        std::snprintf(rightStat, sizeof(rightStat), "PAUSADA (FORA DO CARRO) | %d%%", g_volume.load());
    } else {
        std::snprintf(rightStat, sizeof(rightStat), "VOL %d%%", g_volume.load());
    }
    drawText(rightStat, x + w - 0.010f, y + 0.008f, 0.0132f, 0xCBD5E1FFu, 2);

    std::string trackText;
    if (st == STATION_CLASSICS) {
        trackText = g_mp3.currentTrackLabel();
        if (trackText.size() > 46) {
            trackText.resize(43);
            trackText += "...";
        }
        drawText(trackText.c_str(), x + 0.012f, y + 0.030f, 0.0148f, 0xF8FAFCFFu, 0);

        float prog = g_mp3.progress01();
        float barW = w - 0.024f;
        drawRect(x + 0.012f, y + h - 0.011f, barW, 0.004f, 0x1E293BFFu);
        if (prog > 0.005f) {
            drawRect(x + 0.012f, y + h - 0.011f, barW * prog, 0.004f, accent);
        }
    } else {
        auto snap = g_spotify.snapshot();
        trackText = snap.label;
        if (trackText.size() > 46) {
            trackText.resize(43);
            trackText += "...";
        }
        drawText(trackText.c_str(), x + 0.012f, y + 0.032f, 0.0148f, 0xF8FAFCFFu, 0);
    }
}

void drawRadioMenu() {
    if (!g_menuOpen.load()) return;

    int st = g_station.load();
    auto spSnap = g_spotify.snapshot();

    float mw = 0.345f;
    float rowH = 0.030f;
    float headerH = 0.044f;
    float footerH = 0.032f;
    float totalH = headerH + static_cast<float>(kMenuItems) * rowH + footerH;
    float x = 0.5f - mw * 0.5f;
    float y = 0.22f;

    uint32_t accent = (st == STATION_TOPS) ? 0x1DB954FFu : 0xEC4899FFu;
    drawRect(x, y, mw, totalH, 0x090D18EDu);
    drawRect(x, y, mw, headerH, 0x161F36F5u);
    drawRect(x, y, mw, 0.0032f, accent);
    drawText("VICE RADIO [F6]  |  MP3 & SPOTIFY", x + mw * 0.5f, y + 0.011f, 0.0170f, 0xF8FAFCFFu, 1);

    float ry = y + headerH + 0.005f;
    for (int i = 0; i < kMenuItems; ++i) {
        bool sel = (i == g_menuCursor);
        if (sel) {
            drawRect(x + 0.005f, ry, mw - 0.010f, rowH - 0.003f, 0xEC489944u);
            drawRect(x + 0.005f, ry, 0.003f, rowH - 0.003f, accent);
        }

        const char* left = "";
        char right[64]{};
        uint32_t rightCol = 0x38BDF8FFu;

        switch (i) {
            case 0:
                left = "Estacao Atual";
                std::snprintf(right, sizeof(right), "%s", stationName(st));
                rightCol = (st == STATION_TOPS) ? 0x4ADE80FFu : ((st == STATION_CLASSICS) ? 0xF472B6FFu : 0xF87171FFu);
                break;
            case 1: {
                left = "Reproducao";
                bool playing = (st == STATION_CLASSICS) ? g_mp3.isPlaying() : spSnap.playing;
                std::snprintf(right, sizeof(right), "%s", playing ? "TOCANDO [PAUSAR]" : "PAUSADA [TOCAR]");
                rightCol = playing ? 0x4ADE80FFu : 0xFBBF24FFu;
                break;
            }
            case 2:
                left = "Trocar Faixa";
                std::snprintf(right, sizeof(right), "< ANT  |  PROX >");
                break;
            case 3:
                left = "Volume da Radio";
                std::snprintf(right, sizeof(right), "%d%%", g_volume.load());
                break;
            case 4:
                left = "Ordem (Vice Classics)";
                std::snprintf(right, sizeof(right), "%s", g_shuffle.load() ? "ALEATORIO" : "SEQUENCIAL");
                break;
            case 5:
                left = "Modo de Reproducao";
                std::snprintf(right, sizeof(right), "%s", g_onlyInVehicle.load() ? "SOMENTE NO VEICULO" : "A PE E VEICULO");
                rightCol = g_onlyInVehicle.load() ? 0x38BDF8FFu : 0x4ADE80FFu;
                break;
            case 6:
                left = "Banner na Tela";
                std::snprintf(right, sizeof(right), "%s", g_showBanner.load() ? "ATIVADO" : "OCULTO");
                break;
            case 7:
                left = "Recarregar mods\\musics\\";
                std::snprintf(right, sizeof(right), "%zu .mp3", g_mp3.trackCount());
                rightCol = (g_mp3.trackCount() > 0) ? 0x4ADE80FFu : 0xFBBF24FFu;
                break;
            case 8:
                left = "Abrir App / Playlist Spotify";
                std::snprintf(right, sizeof(right), spSnap.running ? "SPOTIFY ATIVO [ABRIR]" : "NAO ABERTO [ABRIR]");
                rightCol = spSnap.running ? 0x1DB954FFu : 0xFBBF24FFu;
                break;
        }

        char leftTxt[64]{};
        std::snprintf(leftTxt, sizeof(leftTxt), "%s %s", sel ? ">" : " ", left);
        drawText(leftTxt, x + 0.012f, ry + 0.005f, 0.0145f, sel ? 0xFFFFFFFFu : 0xE2E8F0FFu, 0);
        drawText(right, x + mw - 0.012f, ry + 0.005f, 0.0138f, rightCol, 2);
        ry += rowH;
    }

    drawText("F7: Estacao | Numpad 4/5/6: Faixas | +/-: Vol | ESC: Fechar",
             x + mw * 0.5f, y + totalH - 0.023f, 0.0120f, 0x94A3B8FFu, 1);
}

// ---------------------------------------------------------------------------
// Keyboard Handler (F6, F7, Numpad 4/5/6/+/ - )
// ---------------------------------------------------------------------------
void onKeyboard(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || !g_running.load()) return;

    if (g_menuOpen.load()) {
        if (key == VK_F6 || key == VK_ESCAPE || key == VK_BACK) {
            g_menuOpen.store(false);
        } else if (key == VK_UP) {
            g_menuCursor = (g_menuCursor - 1 + kMenuItems) % kMenuItems;
        } else if (key == VK_DOWN) {
            g_menuCursor = (g_menuCursor + 1) % kMenuItems;
        } else if (key == VK_LEFT) {
            adjustMenuItem(g_menuCursor, -1);
        } else if (key == VK_RIGHT || key == VK_RETURN) {
            adjustMenuItem(g_menuCursor, 1);
        }
        return;
    }

    if (wasDownBefore) return;

    if (key == VK_F6) {
        g_menuOpen.store(true);
        triggerBanner();
    } else if (key == VK_F7) {
        cycleStation();
    } else if (key == VK_NUMPAD6) {
        g_reqNext.store(true);
        triggerBanner();
    } else if (key == VK_NUMPAD4) {
        g_reqPrev.store(true);
        triggerBanner();
    } else if (key == VK_NUMPAD5) {
        g_reqTogglePlay.store(true);
        triggerBanner();
    } else if (key == VK_ADD) {
        adjustVolume(5);
    } else if (key == VK_SUBTRACT) {
        adjustVolume(-5);
    }
}

// ---------------------------------------------------------------------------
// Script Fiber Main Loop
// ---------------------------------------------------------------------------
void scriptMain() {
    showNotification("Vice Radio carregado! [F6] Menu  |  [F7] Trocar Radio");

    bool prevInVeh = false;
    uint64_t prevMp3Seq = 0;
    uint64_t prevSpotSeq = 0;

    while (g_running.load()) {
        Ped me = PLAYER::PLAYER_PED_ID();
        bool inVeh = false;
        if (me.valid() && ENTITY::DOES_ENTITY_EXIST(me)) {
            inVeh = (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) != 0);
        }

        if (inVeh != prevInVeh) {
            prevInVeh = inVeh;
            g_inVehicle.store(inVeh);
            if (g_onlyInVehicle.load()) {
                g_reqApplyState.store(true);
                if (inVeh && g_station.load() != STATION_OFF) {
                    triggerBanner(5000);
                }
            }
        }

        if (g_menuOpen.load()) {
            blockGameInput(VH_BLOCK_KEYBOARD);
        }

        if (g_reqApplyState.exchange(false)) {
            applyAudioOutputState();
        }
        if (g_reqRescan.exchange(false)) {
            g_mp3.rescan();
            char note[80]{};
            std::snprintf(note, sizeof(note), "Vice Classics: %zu musica(s) .mp3 carregada(s)", g_mp3.trackCount());
            showNotification(note);
        }
        if (g_reqOpenSpotify.exchange(false)) {
            g_spotify.openSpotifyApp();
            showNotification("Abrindo Spotify...");
        }
        if (g_reqTogglePlay.exchange(false)) {
            int st = g_station.load();
            if (st == STATION_CLASSICS) g_mp3.togglePlayPause();
            else if (st == STATION_TOPS) g_spotify.togglePlayPause();
        }
        if (g_reqNext.exchange(false)) {
            int st = g_station.load();
            if (st == STATION_CLASSICS) g_mp3.next();
            else if (st == STATION_TOPS) g_spotify.next();
        }
        if (g_reqPrev.exchange(false)) {
            int st = g_station.load();
            if (st == STATION_CLASSICS) g_mp3.prev();
            else if (st == STATION_TOPS) g_spotify.prev();
        }

        // Pop up Now Playing banner when a track advances
        uint64_t mp3Seq = g_mp3.trackChangeSeq();
        if (mp3Seq != prevMp3Seq) {
            prevMp3Seq = mp3Seq;
            if (g_station.load() == STATION_CLASSICS) triggerBanner(5000);
        }
        uint64_t spotSeq = g_spotify.trackChangeSeq();
        if (spotSeq != prevSpotSeq) {
            prevSpotSeq = spotSeq;
            if (g_station.load() == STATION_TOPS) triggerBanner(5000);
        }

        drawNowPlayingBanner();
        drawRadioMenu();

        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hMod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hMod;
        DisableThreadLibraryCalls(hMod);
        resolvePaths(hMod);
        loadConfig();
        g_running.store(true);

        g_mp3.setShuffle(g_shuffle.load());
        g_mp3.setVolume(g_volume.load());
        g_mp3.start(g_musicsDir);

        g_spotify.setVolume(g_volume.load());
        g_spotify.start(g_cfg.spotifyUri, g_cfg.spotifyToken);

        scriptRegister(hMod, scriptMain);
        keyboardHandlerRegister(onKeyboard);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_running.store(false);
        g_mp3.shutdown();
        g_spotify.shutdown();
        keyboardHandlerUnregister(onKeyboard);
        scriptUnregister(hMod);
    }
    return TRUE;
}
