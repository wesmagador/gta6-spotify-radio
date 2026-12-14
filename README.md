# ViceRadio — VICE CLASSICS & VICE TOPS no Carrossel Nativo do GTA VI

Plugin `.asi` (**ViceHook**) para **GTA VI (PC / Xbox build 1.0.2.1)** que injeta **2 rádios extras diretamente dentro do carrossel nativo do jogo** — **sem substituir nenhuma rádio original** e **sem modificar nenhum `.rpf` ou `.ttpf` no disco**:

1. **VICE CLASSICS** — Lê **apenas arquivos `.mp3`** colocados em `mods\musics\`, com nome da rádio, ícone customizado, título da música e artista exibidos diretamente na UI nativa do GTA VI.
2. **VICE TOPS** — Rádio **integrada diretamente ao Spotify** (sem precisar do Spotify Desktop), com modo **`premium`** (padrão) ou **`free`** configurável no `ViceRadio.ini`, ícone customizado, título e artista ao vivo no carrossel nativo.

## Como funciona (100% em memória, zero `.rpf`)

- **Injeção dupla no carrossel nativo (`src/native_wheel.h`):** clona uma estação ociosa em memória alocada, limpa as listas de faixas nativas para silenciar o áudio interno da Rockstar nesses slots e adiciona **VICE CLASSICS** e **VICE TOPS** direto na roda de rádio (`Q` / `L1` / `R1` / `D-Pad`).
- **Nome, título da música e artista (`src/native_text_song.h`):** intercepta o dicionário de texto e os handlers de música/artista para mostrar **VICE CLASSICS** / **VICE TOPS** junto com o título e artista da faixa atual debaixo da roda nativa.
- **Ícones customizados (`src/native_logo.h`):** converte `mods\radio_icons\vice_classics.png` (256×256) e `mods\radio_icons\vice_tops.png` (128×128) em BC7 S4K e entrega diretamente pelas requisições DirectStorage em memória (zero alteração em `ttdb_ui.ttpf`).
- **Áudio 3D espacial ao sair do carro (`src/spatial_audio.h`):** ao sair do veículo, a música continua tocando baixinho e abafada vindo da posição do carro conforme você se afasta (até `outside_range_meters`, padrão `30m`), e volta nítida automaticamente ao entrar no carro novamente.

## Controles (enquanto sintonizado em VICE CLASSICS ou VICE TOPS)

- **Escolher a rádio:** use normalmente a **roda de rádio nativa do GTA VI** (`Q` / `Tab` / `L1` / `R1`)
- **`Pause`** — Play / Pausar faixa atual
- **`End`** ou **`]`** — Próxima música
- **`Home`** ou **`[`** — Música anterior
- **`=` (`+`)** / **`-`** — Volume (`0–100%`)
- **`\`** — Ativar/desativar ordem aleatória (`shuffle`)
- **`Insert`** — Recarregar pasta `mods\musics\` e playlist do Spotify

> Sem conflito com `F1` (`Reflex2`), `F3` / `F4` / `T` / `Y` (`ViMPPlus`), `F6` (`ViceMap`), `F8` (`Coop4P`) ou `F11` (`Worldsmith`).

## Configuração (`mods\ViceRadio.ini`)

```ini
[vice_radio]
volume=80
shuffle=1
outside_range_meters=30
play_outside_car=1
show_banner=1

[spotify]
; premium = padrao nativo (faixas completas via Web Playback SDK, sem Spotify Desktop)
; free    = playlist direta sem login (sem Spotify Desktop)
spotify_mode=premium
spotify_playlist=https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M
spotify_client_id=
spotify_port=27654
spotify_refresh_token=
```

### Modo `premium` (Padrão)
Para ouvir faixas completas com sua conta **Spotify Premium**:
1. Crie um app gratuito no [Spotify Developer Dashboard](https://developer.spotify.com/dashboard).
2. Adicione em **Redirect URIs**: `http://127.0.0.1:27654/callback`
3. Cole o **Client ID** em `spotify_client_id=` no `ViceRadio.ini`.
   *(Se `spotify_client_id=` ficar vazio, a rádio toca automaticamente as faixas/previews diretos da playlist configurada.)*

### Modo `free`
Defina `spotify_mode=free` no `ViceRadio.ini` para tocar direto da playlist configurada em `spotify_playlist=` sem login.

## Instalação

Copie para a pasta `mods\` do seu runner (ex.: `C:\Users\Wesley\AppData\Local\larp\mods\`):
- `dist\ViceRadio.asi` e `dist\ViceRadio.ini`
- `dist\radio_icons\` (`vice_classics.png`, `vice_tops.png`)
- Crie `mods\musics\` e coloque seus arquivos **`.mp3`** lá dentro.

## Compilação (Zig)

```bat
build.bat
build\test_radio.exe
python tests\check_pe.py dist\ViceRadio.asi
```
