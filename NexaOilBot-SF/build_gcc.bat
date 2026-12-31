@echo off
setlocal enabledelayedexpansion
rem ============================================================
rem  NexaOilBot.sf — сборка через TDM-GCC (32-bit, MinGW)
rem  Использование:  build_gcc.bat
rem ============================================================

set "GCC=C:\TDM-GCC-64\bin\g++.exe"
set "ROOT=%~dp0"
set "SDK=%ROOT%..\SAMPFUNCS-SDK-5.7.1 (1)\cmake-sf-plugin\lib\SFAPI"
set "OBJ=%ROOT%build_gcc"
set "OUT=%ROOT%build_gcc\NexaOilBot.sf"

if not exist "%OBJ%" mkdir "%OBJ%"

rem  -DSAMPFUNCS_API= : SF API без dllimport — вызовы идут на шимы из src\sf_shim.cpp
set "FLAGS=-m32 -std=c++17 -O1 -DNEXAOILBOT_VERSION=\"1.4\" -DSAMPFUNCS_SAMPVER_037R3_1 -DSAMPFUNCS_API= -I%ROOT%third_party\imgui -I%ROOT%third_party\imgui\backends -w"

set "SRCS=src\dllmain.cpp src\plugin.cpp src\sf_shim.cpp src\flight.cpp src\cycle.cpp src\game_events.cpp src\menu.cpp src\menu_pages.cpp src\cursor.cpp src\mouse_input.cpp src\routes.cpp src\route_crypto.cpp third_party\imgui\imgui.cpp third_party\imgui\imgui_draw.cpp third_party\imgui\imgui_tables.cpp third_party\imgui\imgui_widgets.cpp third_party\imgui\backends\imgui_impl_dx9.cpp third_party\imgui\backends\imgui_impl_win32.cpp"

set "OBJS="
for %%f in (%SRCS%) do (
    set "name=%%~nf"
    set "dst=%OBJ%\!name!.o"
    echo [CXX] %%f
    "%GCC%" %FLAGS% -I"%SDK%" -c "%ROOT%%%f" -o "!dst!"
    if errorlevel 1 (
        echo FAILED: %%f
        exit /b 1
    )
    set "OBJS=!OBJS! "!dst!""
)

echo [LINK] NexaOilBot.sf
"%GCC%" -m32 -shared -o "%OUT%" !OBJS! "%SDK%\SAMPFUNCS.lib" -static-libgcc -static-libstdc++ -lbcrypt -lcomctl32 -ld3d9 -ldwmapi -luser32 -lwindowscodecs -lole32 -luuid -lgdi32 -lshell32 -ladvapi32
if errorlevel 1 (
    echo LINK FAILED
    exit /b 1
)

echo OK: %OUT%
exit /b 0
