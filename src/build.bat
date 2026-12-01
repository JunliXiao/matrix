@echo off
cd /d "%~dp0"
g++ -O3 -s -std=c++17 -finput-charset=UTF-8 -fexec-charset=UTF-8 ^
    matrix.cpp platform\win32.cpp core\wind.cpp core\renderer.cpp core\info_panel.cpp ^
    scenes\matrix_scene.cpp scenes\rain_scene.cpp scenes\snow_scene.cpp ^
    info.o -o matrix.exe -static -lwinmm
