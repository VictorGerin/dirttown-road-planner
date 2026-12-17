@echo off
cd /d "%~dp0.."
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "V=%%i"
call "%V%\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build\h mkdir build\h
cl /nologo /O2 /MT /EHa /std:c++20 /D_CRT_SECURE_NO_WARNINGS /Ithird_party\DirtTownModLoader\sdk tests\test_sticks.cpp mod\src\sticks.cpp /Fobuild\h\ /Fe:build\h\test_sticks.exe || exit /b 1
build\h\test_sticks.exe
