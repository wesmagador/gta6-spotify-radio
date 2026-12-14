#include <winsock2.h>
#include <windows.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(cond)                                                                              \
    do {                                                                                         \
        if (!(cond)) {                                                                           \
            std::fprintf(stderr, "[FAIL] %s:%d: assertion failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                        \
        }                                                                                        \
    } while (0)

#include "../src/spatial_audio.h"
#include "../src/mp3_station.h"
#include "../src/spotify_direct.h"

namespace {

void writeBytes(const std::wstring& path, const std::vector<uint8_t>& data) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    CHECK(f != nullptr);
    if (!data.empty()) {
        std::fwrite(data.data(), 1, data.size(), f);
    }
    std::fclose(f);
}

std::vector<uint8_t> makeId3v2Frame(const char* id, const std::string& text) {
    uint32_t payloadSz = static_cast<uint32_t>(1 + text.size());
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>(id[0]));
    out.push_back(static_cast<uint8_t>(id[1]));
    out.push_back(static_cast<uint8_t>(id[2]));
    out.push_back(static_cast<uint8_t>(id[3]));
    out.push_back(static_cast<uint8_t>((payloadSz >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((payloadSz >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((payloadSz >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(payloadSz & 0xFF));
    out.push_back(0);
    out.push_back(0);
    out.push_back(3);
    out.insert(out.end(), text.begin(), text.end());
    return out;
}

std::vector<uint8_t> makeId3v2File(const std::string& artist, const std::string& title) {
    auto f1 = makeId3v2Frame("TPE1", artist);
    auto f2 = makeId3v2Frame("TIT2", title);
    uint32_t tagSz = static_cast<uint32_t>(f1.size() + f2.size());

    std::vector<uint8_t> out = {'I', 'D', '3', 3, 0, 0};
    out.push_back(static_cast<uint8_t>((tagSz >> 21) & 0x7F));
    out.push_back(static_cast<uint8_t>((tagSz >> 14) & 0x7F));
    out.push_back(static_cast<uint8_t>((tagSz >> 7) & 0x7F));
    out.push_back(static_cast<uint8_t>(tagSz & 0x7F));
    out.insert(out.end(), f1.begin(), f1.end());
    out.insert(out.end(), f2.begin(), f2.end());
    out.push_back(0xFF);
    out.push_back(0xFB);
    out.push_back(0x90);
    out.push_back(0x00);
    return out;
}

std::vector<uint8_t> makeId3v1File(const std::string& artist, const std::string& title) {
    std::vector<uint8_t> out(160, 0);
    size_t base = 32;
    out[base + 0] = 'T';
    out[base + 1] = 'A';
    out[base + 2] = 'G';
    std::memcpy(&out[base + 3], title.data(), std::min<size_t>(title.size(), 30));
    std::memcpy(&out[base + 33], artist.data(), std::min<size_t>(artist.size(), 30));
    return out;
}

double computeRms(const std::vector<int16_t>& stereo) {
    double sum = 0.0;
    for (int16_t s : stereo) {
        double v = static_cast<double>(s);
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(stereo.size()));
}

}  // namespace

int main() {
    std::printf("=== ViceRadio v2 Self-Test ===\n");

    // 1. Strict .mp3 filename filter
    CHECK(vice_radio::isStrictMp3Filename(L"song.mp3"));
    CHECK(vice_radio::isStrictMp3Filename(L"TRACK.MP3"));
    CHECK(!vice_radio::isStrictMp3Filename(L"song.wav"));
    CHECK(!vice_radio::isStrictMp3Filename(L"song.ogg"));
    CHECK(!vice_radio::isStrictMp3Filename(L"song.flac"));
    CHECK(!vice_radio::isStrictMp3Filename(L"song.mp3.bak"));
    CHECK(!vice_radio::isStrictMp3Filename(L".mp3"));
    std::printf("[PASS] Strict .mp3 filter verified\n");

    // 2. ID3v2 / ID3v1 parser
    wchar_t tmpRoot[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpRoot);
    std::wstring testDir = std::wstring(tmpRoot) + L"vice_radio_test_v2";
    CreateDirectoryW(testDir.c_str(), nullptr);
    std::wstring p1 = testDir + L"\\01_track.mp3";
    std::wstring p2 = testDir + L"\\02_track.mp3";
    writeBytes(p1, makeId3v2File("The Weeknd", "Blinding Lights"));
    writeBytes(p2, makeId3v1File("Michael Jackson", "Billie Jean"));

    std::string a1, t1, a2, t2;
    vice_radio::parseMp3Metadata(p1, a1, t1);
    vice_radio::parseMp3Metadata(p2, a2, t2);
    CHECK(a1 == "The Weeknd" && t1 == "Blinding Lights");
    CHECK(a2 == "Michael Jackson" && t2 == "Billie Jean");
    DeleteFileW(p1.c_str());
    DeleteFileW(p2.c_str());
    RemoveDirectoryW(testDir.c_str());
    std::printf("[PASS] ID3v2 & ID3v1 metadata parser verified\n");

    // 3. 3D Spatial Car-Radio Math
    auto inCar = vice_radio::computeSpatialParams(
        true, true, {0, 0, 0}, {0, 0, 0}, {0, -5, 2}, 0.0f, 0.8f, 30.0f);
    CHECK(std::fabs(inCar.gain - 0.8f) < 0.01f);
    CHECK(std::fabs(inCar.muffle) < 0.001f);
    CHECK(std::fabs(inCar.pan) < 0.001f);
    CHECK(inCar.audible);

    // Outside car right next to vehicle on the right (+X while cam faces North +Y yaw=0)
    auto outNearRight = vice_radio::computeSpatialParams(
        false, true, {0, 0, 0}, {2.0f, 0, 0}, {0, 0, 1.5f}, 0.0f, 0.8f, 30.0f);
    CHECK(outNearRight.audible);
    CHECK(outNearRight.gain > 0.25f && outNearRight.gain < 0.45f);
    CHECK(outNearRight.muffle >= 0.75f);
    CHECK(outNearRight.pan > 0.70f);  // Vehicle to the right -> right pan

    // Vehicle to the left (-X)
    auto outNearLeft = vice_radio::computeSpatialParams(
        false, true, {0, 0, 0}, {-2.0f, 0, 0}, {0, 0, 1.5f}, 0.0f, 0.8f, 30.0f);
    CHECK(outNearLeft.pan < -0.70f);

    // Mid distance (15m) quieter than near (2m)
    auto outMid = vice_radio::computeSpatialParams(
        false, true, {0, 0, 0}, {0, 15.0f, 0}, {0, 0, 1.5f}, 0.0f, 0.8f, 30.0f);
    CHECK(outMid.audible && outMid.gain < outNearRight.gain);

    // Out of range (32m > 30m) -> silent, then return into car -> restored at full clarity
    auto outFar = vice_radio::computeSpatialParams(
        false, true, {0, 0, 0}, {0, 32.0f, 0}, {0, 0, 1.5f}, 0.0f, 0.8f, 30.0f);
    CHECK(!outFar.audible && outFar.gain < 0.001f);
    auto backInCar = vice_radio::computeSpatialParams(
        true, true, {0, 32.0f, 0}, {0, 32.0f, 0}, {0, 27.0f, 2.0f}, 0.0f, 0.8f, 30.0f);
    CHECK(backInCar.audible && std::fabs(backInCar.gain - 0.8f) < 0.01f && std::fabs(backInCar.muffle) < 0.001f);
    std::printf("[PASS] 3D spatial math (in-car, outside distance fade, L/R panning, return-to-car) verified\n");

    // 4. 2-Pole Low-Pass Cabin Muffling DSP (10 kHz treble suppressed much more than 150 Hz bass)
    constexpr size_t kFrames = 8192;
    std::vector<int16_t> bass(kFrames * 2);
    std::vector<int16_t> treble(kFrames * 2);
    for (size_t i = 0; i < kFrames; ++i) {
        double t = static_cast<double>(i) / 44100.0;
        int16_t b = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265 * 150.0 * t));
        int16_t h = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265 * 10000.0 * t));
        bass[i * 2] = bass[i * 2 + 1] = b;
        treble[i * 2] = treble[i * 2 + 1] = h;
    }
    vice_radio::SpatialDspState dspBass, dspTreble;
    dspBass.processBuffer(bass.data(), kFrames, 1.0f, 0.0f, 0.90f, 44100.0f);
    dspTreble.processBuffer(treble.data(), kFrames, 1.0f, 0.0f, 0.90f, 44100.0f);
    double bassRms = computeRms(bass);
    double trebleRms = computeRms(treble);
    CHECK(bassRms > trebleRms * 5.0);
    std::printf("[PASS] 2-pole low-pass cabin muffling DSP verified (150Hz=%.1f vs 10kHz=%.1f)\n",
                bassRms, trebleRms);

    // 5. Spotify config & embed playlist parser
    CHECK(vice_radio::parseSpotifyMode("") == vice_radio::SpotifyMode::Premium);
    CHECK(vice_radio::parseSpotifyMode("premium") == vice_radio::SpotifyMode::Premium);
    CHECK(vice_radio::parseSpotifyMode("FREE") == vice_radio::SpotifyMode::Free);
    CHECK(vice_radio::extractSpotifyPlaylistId("https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M?si=123") ==
           "37i9dQZF1DXcBWIGoYBM5M");
    CHECK(vice_radio::extractSpotifyPlaylistId("spotify:playlist:1234567890abcdef") == "1234567890abcdef");

    std::string mockHtml =
        "<script id=\"__NEXT_DATA__\" type=\"application/json\">"
        "{\"props\":{\"pageProps\":{\"state\":{\"data\":{\"entity\":{\"trackList\":["
        "{\"title\":\"Blinding Lights\",\"subtitle\":\"The\\u00a0Weeknd\",\"audioPreview\":{\"url\":\"https://p.scdn.co/mp3-preview/abc123\"}},"
        "{\"title\":\"No Preview\",\"subtitle\":\"Artist\",\"audioPreview\":null},"
        "{\"title\":\"Midnight City\",\"subtitle\":\"M83\",\"audioPreview\":{\"url\":\"https://p.scdn.co/mp3-preview/def456\"}}"
        "]}}}}}}</script>";
    auto tracks = vice_radio::parseSpotifyEmbedHtml(mockHtml);
    CHECK(tracks.size() == 2);
    CHECK(tracks[0].title == "Blinding Lights");
    CHECK(tracks[0].artist == "The Weeknd");
    CHECK(tracks[0].previewUrl == "https://p.scdn.co/mp3-preview/abc123");
    CHECK(tracks[1].title == "Midnight City");
    std::printf("[PASS] Spotify mode/playlist & embed JSON parser verified\n");

    // 6. UTF-8 safe UI ellipsis truncation (no broken multi-byte chars in phone list)
    CHECK(vice_radio::truncateUtf8Ellipsis("Curta", 10) == "Curta");
    std::string accented = "Café & Música Electrônica Muito Longa";
    std::string cut = vice_radio::truncateUtf8Ellipsis(accented, 18);
    CHECK(cut.size() >= 3 && cut.substr(cut.size() - 3) == "...");
    std::wstring wround = vice_radio::utf8ToWide(cut);
    CHECK(!wround.empty());
    std::printf("[PASS] UTF-8 safe truncation for smartphone UI verified\n");

    // 7. RAGE joaat hash helper for UIEVENTS CELLPHONE / VICE_MUSIC_OPEN
    CHECK(vice_radio::joaat("CELLPHONE") == vice_radio::joaat("cellphone"));
    CHECK(vice_radio::joaat("VICE_MUSIC_OPEN") == vice_radio::joaat("vice_music_open"));
    CHECK(vice_radio::joaat("VICE_MUSIC_OPEN") != vice_radio::joaat("VICE_MUSIC_FOCUS"));
    std::printf("[PASS] RAGE joaat hash helper verified\n");

    std::printf("ALL VICERADIO TESTS PASSED!\n");
    return 0;
}
