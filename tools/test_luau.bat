@echo off
rem Compiles and runs mod\road_planner\scripts\road_planner.luau against a fake game (tests\script_mock.luau).
rem Needs luau.exe (https://github.com/luau-lang/luau/releases, luau-windows.zip) in PATH or in tools\luau\.
setlocal
cd /d "%~dp0.."
set "LUAU=luau.exe"
if exist tools\luau\luau.exe set "LUAU=tools\luau\luau.exe"
if not exist build mkdir build
copy /b tests\script_mock.luau + mod\road_planner\scripts\road_planner.luau build\script_test.luau >nul
echo __TEST()>> build\script_test.luau
%LUAU% build\script_test.luau
