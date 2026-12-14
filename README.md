# ViceRadio — App **Vice Music** (MP3 & Spotify) 100% Nativo no Celular do GTA VI

Plugin `.asi` (**ViceHook**) + overlay UI virtual (`vicerpf_mods.dll` / `mods\rpf\data.rpf`) para **GTA VI (PC)** que adiciona o aplicativo **Vice Music** inteiramente dentro da tela 3D do celular do jogo (**sem modificar nenhum arquivo original `.rpf` do jogo** e **sem nenhum menu lateral externo**). Escolha suas músicas **`.mp3`** locais ou da playlist do **Spotify** diretamente pelos cartões dentro do smartphone e continue ouvindo **junto com o personagem** em qualquer lugar (a pé, correndo, dirigindo etc.).

## Recursos Principais

- **Zero alterações nos arquivos originais do jogo:** usa overlay virtual via **`vicerpf_mods.dll`** + **`mods\rpf\data.rpf`** (`data.rpf` original em `D:\Jogos Portados\GTA 6\` permanece 100% intacto!).
- **Ícone alinhado na grade do celular:** injeta o ícone circular rosa com fone branco (**`Vice Music`**) na 4ª fileira, 3ª coluna (ao lado de **Configurações**), usando o destaque circular nativo da Rockstar.
- **Aplicativo 100% dentro da tela 3D do celular (estilo Academia / Fitness):**
  - Ao clicar no ícone rosa dentro do celular, a própria tela do smartphone abre o app **Vice Music** (zero janela/menu 2D flutuando na lateral!).
  - Alterna entre **Vice Classics • MP3 Local** e **Vice Tops • Spotify** pelo cartão de Fonte de Áudio.
  - Barra de **Volume** nativa (`UIMeter` de `0%` a `100%`), botões **Tocar / Pausar**, **Próxima Faixa**, **Faixa Anterior**, **Volume +10% / -10%**, **Aleatório**, **Parar**, **Atualizar Lista** e **Voltar ao Início**.
  - Ao fechar o aplicativo ou guardar o celular (`Esc` / `Backspace` / `B`), a música **continua tocando com o personagem**.
- **MP3 (`Vice Classics`):** lê **apenas arquivos `.mp3`** dentro da pasta `mods\musics\` (até 20 faixas listadas diretamente nos cartões do celular).
- **Spotify (`Vice Tops`):** integração **direta com o Spotify** (sem Spotify Desktop aberto), com opção **`premium`** (padrão) ou **`free`** no `ViceRadio.ini`.

## Como Usar no Jogo

1. Abra o celular do GTA VI, navegue até o ícone **rosa com fone de ouvido** (ao lado de **Configurações**) e aperte **Selecionar (`Enter` / `Espaço` / `A`)**.
2. Navegue dentro da própria tela do celular com as setas / D-Pad:
   - Clique no cartão de **Fonte de Áudio** para alternar entre **MP3 Local** e **Spotify**
   - Clique em qualquer música listada para tocar imediatamente
   - Use os cartões de controle para pausar, trocar de faixa, mudar volume, ativar aleatório ou voltar à tela inicial do celular (`Voltar ao Início`)
   - Guardar o celular (`Esc` / `Backspace` / `B`) mantém a música tocando junto com o personagem.

> Ao adicionar novas músicas `.mp3` em `mods\musics\` (com o jogo fechado), execute `python phone_rpf_mod\build_phone_ui.py` para atualizar os títulos na tela 3D do celular e reempacotar `mods\rpf\data.rpf`.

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
   *(Se `spotify_client_id=` ficar vazio, a aba Spotify lista e reproduz automaticamente os streams/previews diretos da playlist configurada.)*

### Modo `free`
Defina `spotify_mode=free` no `ViceRadio.ini` para navegar pelas faixas da playlist configurada em `spotify_playlist=` e tocar sem login.

## Instalação

Copie para a pasta `mods\` do seu runner (ex.: `C:\Users\Wesley\AppData\Local\larp\mods\`):
- `dist\ViceRadio.asi` e `dist\ViceRadio.ini`
- `vicerpf_mods.dll` e `mods\rpf\data.rpf` gerado por `python phone_rpf_mod\build_phone_ui.py` *(para remover o app do celular, basta apagar `vicerpf_mods.dll` e `mods\rpf\`)*
- Crie `mods\musics\` e coloque seus arquivos **`.mp3`** lá dentro.

## Compilação

```bat
python phone_rpf_mod\build_phone_ui.py
build.bat
build\test_radio.exe
python tests\check_pe.py dist\ViceRadio.asi
```
