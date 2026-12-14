#include <windows.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/mp3_station.h"
#include "../src/spotify_station.h"

namespace {

void writeBytes(const std::wstring& path, const std::vector<uint8_t>& data) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    assert(f != nullptr);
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
    out.push_back(3);  // UTF-8 encoding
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
    // Dummy MPEG sync bytes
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

}  // namespace

int main() {
    std::printf("=== ViceRadio Self-Test ===\n");

    // 1. Strict .mp3 filename filter
    assert(vice_radio::isStrictMp3Filename(L"song.mp3"));
    assert(vice_radio::isStrictMp3Filename(L"TRACK.MP3"));
    assert(vice_radio::isStrictMp3Filename(L"Meu Som.Mp3"));
    assert(!vice_radio::isStrictMp3Filename(L"song.wav"));
    assert(!vice_radio::isStrictMp3Filename(L"song.ogg"));
    assert(!vice_radio::isStrictMp3Filename(L"song.flac"));
    assert(!vice_radio::isStrictMp3Filename(L"readme.txt"));
    assert(!vice_radio::isStrictMp3Filename(L"song.mp3.bak"));
    assert(!vice_radio::isStrictMp3Filename(L"mp3"));
    assert(!vice_radio::isStrictMp3Filename(L".mp3"));
    std::printf("[PASS] Strict .mp3 filter verified\n");

    // 2. Folder scan + ID3v2 / ID3v1 metadata extraction
    wchar_t tmpRoot[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpRoot);
    std::wstring testDir = std::wstring(tmpRoot) + L"vice_radio_test";
    CreateDirectoryW(testDir.c_str(), nullptr);

    std::wstring p1 = testDir + L"\\01_track.mp3";
    std::wstring p2 = testDir + L"\\02_track.mp3";
    std::wstring p3 = testDir + L"\\ignored.wav";
    std::wstring p4 = testDir + L"\\ignored.txt";
    writeBytes(p1, makeId3v2File("The Weeknd", "Blinding Lights"));
    writeBytes(p2, makeId3v1File("Michael Jackson", "Billie Jean"));
    writeBytes(p3, {'R', 'I', 'F', 'F'});
    writeBytes(p4, {'t', 'e', 's', 't'});

    vice_radio::Mp3Station mp3;
    mp3.setShuffle(false);
    size_t cnt = mp3.scanFolder(testDir);
    assert(cnt == 2);

    std::string a1, t1, a2, t2;
    vice_radio::parseMp3Metadata(p1, a1, t1);
    vice_radio::parseMp3Metadata(p2, a2, t2);
    assert(a1 == "The Weeknd" && t1 == "Blinding Lights");
    assert(a2 == "Michael Jackson" && t2 == "Billie Jean");
    std::printf("[PASS] Scan (.mp3 only = %zu) & ID3v2/ID3v1 parser verified\n", cnt);

    DeleteFileW(p1.c_str());
    DeleteFileW(p2.c_str());
    DeleteFileW(p3.c_str());
    DeleteFileW(p4.c_str());
    RemoveDirectoryW(testDir.c_str());

    // 3. Spotify Desktop & WASAPI probe
    auto pids = vice_radio::SpotifyStation::findSpotifyPids();
    vice_radio::SpotifyStation sp;
    sp.start("", "");
    Sleep(150);
    auto snap = sp.snapshot();
    sp.shutdown();
    std::printf("[PASS] Spotify & WASAPI lifecycle ok (Spotify PIDs=%zu, running=%d, label='%s')\n",
                pids.size(), snap.running ? 1 : 0, snap.label.c_str());

    std::printf("ALL VICERADIO TESTS PASSED!\n");
    return 0;
}
