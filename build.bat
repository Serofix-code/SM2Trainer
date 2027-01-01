@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build mkdir build
set MH=third_party\minhook
cl /nologo /O2 /EHa /MT /std:c++17 /utf-8 /DUNICODE /D_UNICODE /I %MH%\include /LD /Fobuild\ ^
  src\proxy.cpp src\main.cpp src\game.cpp src\assets.cpp src\input.cpp src\menu.cpp ^
  %MH%\src\hook.c %MH%\src\buffer.c %MH%\src\trampoline.c %MH%\src\hde\hde64.c ^
  /Fe:build\SM2Trainer.dll /link user32.lib gdi32.lib gdiplus.lib psapi.lib || exit /b 1
rem the same trainer as version.dll, for starting with the game
link /nologo /DLL /OUT:build\version.dll build\main.obj build\game.obj build\assets.obj build\input.obj build\menu.obj build\hook.obj build\buffer.obj build\trampoline.obj build\hde64.obj build\proxy.obj user32.lib gdi32.lib gdiplus.lib psapi.lib || exit /b 1
cl /nologo /O2 /EHsc /MT /std:c++17 /Fobuild\ src\launcher.cpp /Fe:build\SM2Trainer.exe || exit /b 1
