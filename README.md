# ViceRadio — App **Vice Music** (MP3 & Spotify) no Celular do GTA VI

Plugin `.asi` (**ViceHook**) para **GTA VI (PC)** que adiciona o aplicativo **Vice Music** acoplado ao celular do jogo (**sem modificar nenhum arquivo `.rpf`**), permitindo escolher suas músicas **`.mp3`** locais ou faixas do **Spotify** diretamente pela tela do celular e continuar ouvindo **junto com o personagem** em qualquer lugar (a pé, correndo, dirigindo etc.).

## Recursos Principais

- **Zero alterações em `.rpf` do jogo:** todas as 24 rádios originais do GTA VI ficam 100% intactas.
- **Ícone circular integrado no layout do celular:** quando você abre o celular do GTA VI, o ícone circular **`Vice Music`** aparece na grade do aparelho (por padrão no espaço livre ao lado das Configurações, ajustável com **`Alt + Setas`** e **`Alt + +/-`** e salvo no `.ini`).
- **Player estilo smartphone (`Vice Music`):**
  - Mostra relógio ao vivo do jogo, aba **MP3 (Local)** e aba **SPOTIFY**.
  - Lista rolável para você escolher a música exata que quer ouvir.
  - Quando você fecha/minimiza o celular (`Esc` / `Backspace` / `F6`), a música **continua tocando com o personagem**.
- **Aba MP3 (`Vice Classics`):** lê **apenas arquivos `.mp3`** dentro da pasta `mods\musics\` (com tags ID3v1/ID3v2).
- **Aba Spotify (`Vice Tops`):** integração **direta com o Spotify** (sem Spotify Desktop aberto), com opção **`premium`** (padrão) ou **`free`** no `ViceRadio.ini`.

## Controles

- **`F6`**, **`M` / `Y` no controle** ou **clicar no ícone circular do Vice Music** com o celular aberto: abre / minimiza o app **Vice Music**
- **`Alt + Setas`** e **`Alt + +` / `-`** (com o celular aberto): ajusta posição e tamanho do ícone circular na grade do seu telefone (salva automático em `ViceRadio.ini`)
- **`F7`** — Play / Pause rápido a qualquer momento sem precisar abrir o celular
- **Dentro do app (`Vice Music` aberto):**
  - `Setas Cima / Baixo` (ou D-Pad): navega na lista de músicas (`PageUp`/`PageDown` pula 5 linhas)
  - `Enter` / `Espaço` / `A` (controle): toca imediatamente a música selecionada
  - `Setas Esq / Dir` / `Tab` / `L1 / R1`: alterna entre **MP3 (Local)** e **SPOTIFY**
  - `P`: pausar / retomar • `N` / `]`: próxima faixa • `B` / `[`: faixa anterior
  - `+` / `-`: ajusta o volume (`0–100%`)
  - `S`: ativa/desativa ordem aleatória (`shuffle`)
  - `R`: reescaneia `mods\musics\` e recarrega playlist do Spotify
  - `X` / `Delete` / `X` (controle): parar reprodução
  - `Esc` / `Backspace` / `F6` / `B` (controle): minimiza o celular (a música continua tocando com o personagem!)

> Sem conflito com `F1` (`Reflex2`), `F3` / `F4` / `T` / `Y` chat (`ViMPPlus`), `F8` (`Coop4P`) ou `PageUp/PageDown` fora do app.

## Configuração (`mods\ViceRadio.ini`)

```ini
[vice_radio]
active_tab=0
volume=80
shuffle=0
show_now_playing=1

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
   *(Se `spotify_client_id=` ficar vazio, a aba Spotify lista e reproduz automaticamente os previews diretos da playlist configurada.)*

### Modo `free`
Defina `spotify_mode=free` no `ViceRadio.ini` para navegar pelas faixas da playlist configurada em `spotify_playlist=` e tocar sem login.

## Instalação

Copie para a pasta `mods\` do seu runner (ex.: `C:\Users\Wesley\AppData\Local\larp\mods\`):
- `dist\ViceRadio.asi`
- `dist\ViceRadio.ini`
- `dist\radio_icons\` (`vice_classics.png`, `vice_tops.png`)
- Crie `mods\musics\` e coloque seus arquivos **`.mp3`** lá dentro.

## Compilação (Zig)

```bat
build.bat
build\test_radio.exe
python tests\check_pe.py dist\ViceRadio.asi
```
