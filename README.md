# ViceRadio — Rádio Customizada de Veículo para GTA VI

Plugin `.asi` (**ViceHook**) para **GTA VI (PC)** que adiciona **2 rádios extras de veículo** (**Vice Classics** para seus `.mp3` locais e **Vice Tops** integrado diretamente ao **Spotify**), com **carrossel transparente no estilo do GTA VI ao apertar `F6` dentro do carro** e áudio 3D espacial ao sair do veículo — **sem modificar nenhum arquivo original do jogo**.

## Recursos Principais

- **Zero alterações nos arquivos do jogo:** 100% plugin `.asi` + imagens em `mods\radio_icons\`, sem editar `.rpf`.
- **Somente dentro de veículos:** o carrossel com **`F6`** abre exclusivamente quando você está em um veículo (e fecha automaticamente ao sair).
- **Carrossel transparente estilo GTA VI:** exibe apenas as **2 rádios extras** (**VICE CLASSICS** e **VICE TOPS**), com fundo transparente, indicador `[L1] --- [R1]` e opção `[X] DESLIGAR`.
- **Vice Classics (`mods\musics\`):** lê **apenas arquivos `.mp3`** dentro de `mods\musics\`.
- **Vice Tops (Spotify direto):** integração direta sem precisar do Spotify Desktop aberto, configurável em `ViceRadio.ini` (`spotify_mode=premium` padrão ou `spotify_mode=free`).
- **Áudio 3D ao sair do carro:** continua tocando abafado e direcionado a partir da posição do veículo conforme você se afasta (até `outside_range_meters`, padrão `30m`), e volta ao áudio limpo e na mesma estação quando você entra novamente no carro.

## Controles (dentro do veículo)

- **`F6`** — Abre/fecha o carrossel transparente das 2 rádios (funciona somente dentro do veículo)
- **Com o carrossel aberto:**
  - `Setas Esq / Dir` / `Q` / `E` / `Tab` / `L1` / `R1`: alterna entre **VICE CLASSICS** e **VICE TOPS**
  - `X` / `Delete` / `X` (controle): desliga a rádio customizada e fecha o carrossel
  - `Enter` / `Espaço` / `Esc` / `A` / `B`: fecha o carrossel mantendo a rádio tocando
  - `Setas Cima / Baixo` / `+` / `-`: ajusta o volume (`0–100%`)
  - `N` / `]`: próxima faixa • `B` / `[`: faixa anterior
  - `P` / `Y` (controle): pausar / retomar
  - `S`: ativa/desativa ordem aleatória (`shuffle`)
  - `R`: reescaneia `mods\musics\` e recarrega playlist do Spotify

> Sem conflito com `F1` (`Reflex2`), `F3` / `F4` / `T` / `Y` chat (`ViMPPlus`) ou `F8` (`Coop4P`).

## Configuração (`mods\ViceRadio.ini`)

```ini
[vice_radio]
station=0
volume=80
shuffle=1
outside_range_meters=30
play_outside_car=1
show_banner=1
auto_yield_native_radio=0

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
