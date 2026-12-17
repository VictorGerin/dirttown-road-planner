@echo off
rem build.bat - builds the core, the simulator, the tests and (with "mod") the game DLL.
rem   build.bat          core + rp_sim.exe + rp_tests.exe, then runs the tests
rem   build.bat mod      also mod\road_planner\road_planner.dll (needs the Mod Loader SDK, see tools\fetch_sdk.bat)
rem Run from a "x64 Native Tools Command Prompt for VS", or let this script find vcvars64.bat.
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto :have_cl
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" echo vswhere.exe nao encontrado: abra o "x64 Native Tools Command Prompt for VS".& exit /b 1
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR echo Visual Studio com C++ nao encontrado.& exit /b 1
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
:have_cl

if not exist build mkdir build
set CFLAGS=/nologo /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS /Icore\include

cl %CFLAGS% core\src\rp.c sim\sim.c /Fobuild\ /Fe:build\rp_sim.exe || exit /b 1
cl %CFLAGS% core\src\rp.c tests\test_core.c /Fobuild\ /Fe:build\rp_tests.exe || exit /b 1
build\rp_tests.exe || exit /b 1
cl /nologo /O2 /W3 /MT /EHsc /std:c++20 tests\test_view.cpp /Fobuild\ /Fe:build\view_tests.exe || exit /b 1
build\view_tests.exe || exit /b 1

powershell -NoProfile -ExecutionPolicy Bypass -File tools\make_scripts.ps1 || exit /b 1

if /i not "%1"=="mod" exit /b 0

if not defined DTML set "DTML=%~dp0third_party\DirtTownModLoader"
if not exist "%DTML%\sdk\modloader.h" ( echo SDK do Mod Loader nao encontrado em %DTML%. Rode tools\fetch_sdk.bat. & exit /b 1 )
set "IMGUI=%DTML%\third_party\imgui-1.92.9-docking"
set "CFG=/I"%IMGUI%" /DIMGUI_USER_CONFIG=\"%DTML:\=/%/sdk/imconfig_game.h\""
if not exist build\imgui mkdir build\imgui
if not exist build\imgui\imgui.obj (
  cl /nologo /O2 /MT /EHa /std:c++20 /DNDEBUG /W1 %CFG% /c /Fobuild\imgui\ "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" || exit /b 1
)
if not exist build\mod mkdir build\mod
cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /Icore\include /c core\src\rp.c /Fobuild\mod\rp.obj || exit /b 1
cl /nologo /MP /O2 /MT /EHa /std:c++20 /DNDEBUG /W3 /D_CRT_SECURE_NO_WARNINGS /Icore\include /I"%DTML%\sdk" %CFG% mod\src\*.cpp build\mod\rp.obj build\imgui\*.obj /Fobuild\mod\ /LD /Fe:mod\road_planner\road_planner.dll /link user32.lib || exit /b 1
rem the panel with no game: the same code, without DllMain and the game's memory
if not exist build\panel mkdir build\panel
cl /nologo /O2 /MT /EHa /std:c++20 /DNDEBUG /W3 /D_CRT_SECURE_NO_WARNINGS /Icore\include /I"%DTML%\sdk" %CFG% /MP tests\test_panel.cpp mod\src\panel.cpp mod\src\minimap.cpp mod\src\stakes.cpp mod\src\planting.cpp mod\src\planning.cpp mod\src\projects.cpp mod\src\ground_feed.cpp build\mod\rp.obj build\imgui\*.obj /Fobuild\panel\ /Fe:build\panel_tests.exe /link user32.lib || exit /b 1
build\panel_tests.exe %PANEL_PICTURES% || exit /b 1
echo.
echo DLL pronta: mod\road_planner\road_planner.dll
