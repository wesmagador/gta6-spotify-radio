# ViceRadio — Rádios Extras no Estilo GTA VI + Áudio 3D + Spotify Direto

Plugin `.asi` (**ViceHook**) para **GTA VI (PC)** que adiciona um **carrossel horizontal idêntico ao HUD de rádio do GTA VI** com **duas estações extras** (sem substituir nem alterar nenhuma rádio original da Rockstar), **áudio espacial 3D abafado vindo do carro após sair dele** e integração **direta com o Spotify** (sem exigir o Spotify Desktop aberto).

## O que vem nas rádios extras

1. **`RÁDIO DO JOGO`** — mantém todas as rádios originais do GTA VI intactas. Se você girar a roda nativa do jogo, o mod devolve o controle automaticamente.
2. **`VICE CLASSICS`** — rádio retrô que lê **apenas arquivos `.mp3`** dentro da pasta `mods\musics\` (com tags ID3 e ordem aleatória ou sequencial).
3. **`VICE TOPS`** — rádio **integrada diretamente ao Spotify**, sem depender do aplicativo Spotify Desktop, com opção no `ViceRadio.ini` para escolher entre **`premium`** (padrão) e **`free`**.
4. **`DESLIGADO`** — desliga as rádios customizadas.

## Áudio 3D de Rádio do Carro (Estilo GTA)

- **Dentro do veículo:** áudio estéreo limpo e completo (`muffle = 0`).
- **Ao sair do carro:** a música continua tocando **suavemente e abafada vindo de dentro do veículo** (filtro passa-baixas acústico + atenuação pela distância até ~30 metros + balanço estéreo esquerda/direita conforme você anda e vira a câmera em volta do carro).

## Controles

- **`F6`** — Abre / fecha o carrossel visual de rádios estilo GTA VI
- **`F7`** — Troca rapidamente para a próxima estação (`Rádio do Jogo` -> `Vice Classics` -> `Vice Tops` -> `Desligado`)
- **Com o carrossel aberto (`F6`):**
  - `Seta Esquerda / Direita` ou `L1 / R1` (controle): muda de estação
  - `X` ou `Delete`: desliga (`DESLIGADO`)
  - `N` / `]` e `B` / `[`: próxima / anterior faixa
  - `Seta Cima / Baixo`: volume (`0–100%`)
  - `P`: pausar / retomar
  - `R`: reescanear a pasta `mods\musics\`

> Sem conflito com `F1` (`Reflex2`), `F3` / `F4` / `T` / `Y` (`ViMPPlus`), `F8` (`Coop4P`) ou `PageUp/PageDown`.

## Como Configurar o Spotify (`mods\ViceRadio.ini`)

No arquivo `ViceRadio.ini` dentro da pasta `mods\`:

```ini
[vice_radio]
station=0
volume=80
shuffle=1
outside_range_meters=30
play_outside_car=1
show_banner=1

[spotify]
; premium = padrao nativo (faixas completas via Web Playback SDK)
; free    = playlist direta sem login (sem Spotify Desktop)
spotify_mode=premium
spotify_playlist=https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M
spotify_client_id=
spotify_port=27654
spotify_refresh_token=
```

### Modo `premium` (Padrão)
Para reproduzir faixas completas direto da sua conta **Spotify Premium** pelo **Spotify Web Playback SDK** embutido:
1. Acesse [Spotify Developer Dashboard](https://developer.spotify.com/dashboard) e crie um app gratuito.
2. Em **Redirect URIs**, adicione: `http://127.0.0.1:27654/callback`
3. Copie o **Client ID** e cole em `spotify_client_id=` no `ViceRadio.ini`.
4. Ao selecionar `VICE TOPS` no jogo pela primeira vez, faça o login único OAuth — o `spotify_refresh_token` fica salvo no `.ini` para os próximos jogos.
   *(Se `spotify_client_id=` ficar vazio, a rádio toca automaticamente via stream direto da playlist para você já ouvir música imediatamente).*

### Modo `free`
Altere `spotify_mode=free` no `ViceRadio.ini`:
- Não precisa de conta Premium nem Client ID; busca as faixas diretamente da playlist configurada em `spotify_playlist=` e reproduz com áudio 3D completo dentro/fora do carro.

## Instalação

Copie para a pasta `mods\` do seu runner (ex.: `C:\Users\Wesley\AppData\Local\larp\mods\`):
- `dist\ViceRadio.asi`
- `dist\ViceRadio.ini`
- `dist\radio_icons\` (`radio_native.png`, `vice_classics.png`, `vice_tops.png`, `radio_off.png`)
- Crie a pasta `mods\musics\` e coloque seus arquivos **`.mp3`** lá dentro.

## Compilação (Zig)

```bat
build.bat
build\test_radio.exe
python tests\check_pe.py dist\ViceRadio.asi
```
