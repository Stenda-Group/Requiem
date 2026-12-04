@echo off
rem Builds Requiem (Release, 32-bit) and, with --install, installs it into the game folder
rem (nvCPL.dll and Requiem.exe, the launcher, next to the executable; Requiem\Requiem.dll).
rem The game must be closed to install. The launcher needs the .NET SDK (dotnet).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0.."
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build build || exit /b 1
dotnet build launcher -c Release -nologo -v q -o build\launcher || exit /b 1
if "%1"=="--install" cmake --install build || exit /b 1
echo Build complete.
