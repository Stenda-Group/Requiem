@echo off
rem Compile Requiem (Release, 32 bits) et, avec --installer, l'installe dans le dossier du jeu
rem (nvCPL.dll à côté de l'exécutable, Requiem\Requiem.dll). Le jeu doit être fermé pour installer.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0.."
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build build || exit /b 1
if "%1"=="--installer" cmake --install build || exit /b 1
echo Compilation terminee.
