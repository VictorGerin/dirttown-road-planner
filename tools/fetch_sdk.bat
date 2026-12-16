@echo off
rem Downloads the Dirt Town Mod Loader (SDK headers + Dear ImGui 1.92.9) into third_party\, for "build.bat mod".
cd /d "%~dp0.."
if exist third_party\DirtTownModLoader\sdk\modloader.h ( echo SDK ja esta em third_party\DirtTownModLoader & exit /b 0 )
if not exist third_party mkdir third_party
git clone --depth 1 https://github.com/veilednet/DirtTownModLoader.git third_party\DirtTownModLoader
