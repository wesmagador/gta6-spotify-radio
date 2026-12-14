# GTA 6 Custom Radio (`ViceRadio.asi` — Vice Classics MP3 & Vice Tops Spotify)

Mod em C++17 para **Grand Theft Auto VI** (ViceHook 0.3.2 / Vodka / Larp) que adiciona **2 estações de rádio personalizadas** com HUD neon e controle de volume independente:

1. **`Vice Classics`** — Toca suas músicas locais colocadas em `mods\musics\` (**aceita estritamente arquivos `.mp3`**), com leitura de tags ID3v1/ID3v2 (`Artista - Música`), barra de progresso e ordem aleatória ou sequencial.
2. **`Vice Tops`** — Rádio integrada ao **Spotify**:
   - **Plug & Play (sem precisar de chave de API):** detecta o **Spotify Desktop** aberto no PC, lê artista/música ao vivo pelo título da janela, controla Play/Pause/Próxima/Anterior sem tirar o foco do jogo e ajusta o volume/mudo exclusivo do `Spotify.exe` via **Windows WASAPI** (`ISimpleAudioVolume`).
   - **Opcional (Spotify Web API):** você pode informar `spotify_uri` (para abrir uma playlist direto pelo menu) e `spotify_access_token` no `ViceRadio.ini` para consultar/controlar via `api.spotify.com`.

---

## Como Instalar

1. Copie [`dist/ViceRadio.asi`](dist/ViceRadio.asi) e [`dist/ViceRadio.ini`](dist/ViceRadio.ini) para a pasta `mods` do seu runner:
   - **Vodka:** `%LOCALAPPDATA%\larp\mods\`
   - **Larp-AMD:** `%LOCALAPPDATA%\CNF-Larp-AMD\mods\`
2. Crie (ou use a já criada) pasta **`musics`** dentro de `mods\`:
   - Ex.: `%LOCALAPPDATA%\larp\mods\musics\`
   - Coloque nela suas músicas **`.mp3`** para a rádio **`Vice Classics`** *(outros formatos são ignorados)*.
3. Para a rádio **`Vice Tops`**, basta deixar o aplicativo **Spotify** aberto no Windows (ou usar o botão `Abrir App / Playlist Spotify` no menu `F6`).

---

## Controles no Jogo

| Tecla | Função |
|---|---|
| **`F6`** | Abre/fecha o menu **`VICE RADIO [F6]`** |
| **`F7`** | Alterna rápido entre as rádios: **`RADIO OFF` → `VICE CLASSICS [MP3]` → `VICE TOPS [SPOTIFY]`** |
| **`Numpad 6`** / **`Numpad 4`** | Próxima / Música anterior |
| **`Numpad 5`** | Tocar / Pausar |
| **`Numpad +`** / **`Numpad -`** | Aumentar / Diminuir volume da rádio |

- **Somente no veículo / A pé:** no menu `F6` você escolhe se a rádio pausa automaticamente ao sair do carro (`SOMENTE NO VEICULO`, padrão) ou continua tocando a pé (`A PE E VEICULO`).
- **Auto-silenciamento:** ao trocar de `Vice Tops` para `Vice Classics` ou `RADIO OFF` (ou sair do carro), o Spotify é pausado e silenciado automaticamente via WASAPI para não sobrepor com o áudio do jogo.

---

## Compilação e Testes

Requer **Zig C++** em `build.bat`:

```bat
build.bat
build\test_radio.exe
python tests\check_pe.py dist\ViceRadio.asi
```
