@echo off
rem Builds the Nexus Mods copy of Requiem in build-nexus: the same Requiem, without the online
rem update (src\requiem\UpdateOffline.cpp, no WinHTTP), and dist\requiem-v<version>-nexus.zip
rem without the launcher (Requiem.exe installs and updates from GitHub). Nexus forbids a mod
rem that downloads files.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0.."
cmake -S . -B build-nexus -G Ninja -DCMAKE_BUILD_TYPE=Release -DREQUIEM_NEXUS=ON || exit /b 1
cmake --build build-nexus || exit /b 1
py -3 tools\publish.py --nexus || exit /b 1
