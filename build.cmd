@echo off
setlocal
set PATH=C:\w64devkit\bin;%PATH%
cd /d "%~dp0"
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=C:/w64devkit/bin/g++.exe -DCMAKE_MAKE_PROGRAM=C:/w64devkit/bin/mingw32-make.exe
if errorlevel 1 pause & exit /b 1
cmake --build build --config Release -j 4
if errorlevel 1 pause & exit /b 1
if not exist dist mkdir dist
copy /y build\FolderLauncher.exe dist\FolderLauncher.exe >nul
