@echo off
setlocal
cd /d "%~dp0"

set "ZIG=D:\Programas\Zip\zig.exe"
set "ZIG_GLOBAL_CACHE_DIR=%~dp0build\zig-global"
set "ZIG_LOCAL_CACHE_DIR=%~dp0build\zig-local"

if not exist build mkdir build
if not exist dist mkdir dist
if not exist dist\radio_icons mkdir dist\radio_icons

set "BUILD_WARN=0"

echo [1/3] Gerando sdk\libViceHook.a...
"%ZIG%" dlltool -m i386:x86-64 -d sdk\ViceHook.def -l sdk\libViceHook.a -D ViceHook.dll
if errorlevel 1 exit /b 1

echo [2/3] Compilando dist\ViceRadio.asi...
"%ZIG%" c++ -target x86_64-windows-gnu -std=c++17 -O2 -shared -DWIN32_LEAN_AND_MEAN -DNOMINMAX -Wall -Wextra -Wno-unknown-pragmas src\vice_radio.cpp sdk\libViceHook.a -o build\ViceRadio.asi -lmfplat -lmfreadwrite -lwindowscodecs -lole32 -lwinmm -lwinhttp -lws2_32 -lshell32 -luser32
if errorlevel 1 exit /b 1
copy /Y "build\ViceRadio.asi" "dist\ViceRadio.asi" >nul
if errorlevel 1 (
    echo [AVISO] Nao foi possivel sobrescrever dist\ViceRadio.asi
    set "BUILD_WARN=1"
)

if exist "%LOCALAPPDATA%\larp\mods" (
    if not exist "%LOCALAPPDATA%\larp\mods\musics" mkdir "%LOCALAPPDATA%\larp\mods\musics"
    if not exist "%LOCALAPPDATA%\larp\mods\radio_icons" mkdir "%LOCALAPPDATA%\larp\mods\radio_icons"
    copy /Y "dist\radio_icons\*.png" "%LOCALAPPDATA%\larp\mods\radio_icons\" >nul
    copy /Y "build\ViceRadio.asi" "%LOCALAPPDATA%\larp\mods\ViceRadio.asi" >nul
    if errorlevel 1 (
        echo [AVISO] Nao foi possivel copiar para %LOCALAPPDATA%\larp\mods\ViceRadio.asi ^(feche o GTA 6 se estiver aberto^).
        set "BUILD_WARN=1"
    ) else (
        echo [OK] Copiado para %LOCALAPPDATA%\larp\mods\ViceRadio.asi
    )
    if not exist "%LOCALAPPDATA%\larp\mods\ViceRadio.ini" (
        copy /Y "dist\ViceRadio.ini" "%LOCALAPPDATA%\larp\mods\ViceRadio.ini" >nul
    )
)

echo [3/3] Compilando build\test_radio.exe...
"%ZIG%" c++ -target x86_64-windows-gnu -std=c++17 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DVICERADIO_NO_MF -Wall -Wextra -Wno-unknown-pragmas tests\test_radio.cpp -o build\test_radio.exe -lwindowscodecs -lole32 -lshell32 -luser32
if errorlevel 1 exit /b 1

if "%BUILD_WARN%"=="1" (
    echo Build concluido com avisos ^(algum arquivo em uso foi ignorado^).
) else (
    echo Build concluido com sucesso!
)
exit /b 0
