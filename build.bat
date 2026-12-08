@echo off
setlocal
cd /d "%~dp0"

if not exist build mkdir build

set "VS_X64="
for %%P in (
    "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) do (
    if not defined VS_X64 if exist %%P set "VS_X64=%%~P"
)

if defined VS_X64 call "%VS_X64%" >nul

cl.exe /nologo /std:c++20 /O2 /W4 /sdl /EHsc /MT /guard:cf /DUNICODE /D_UNICODE src\main.cpp /Fe:build\Ko4FunPazarSC.exe /Fo:build\ /link user32.lib gdi32.lib gdiplus.lib comctl32.lib shell32.lib advapi32.lib /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT
if %errorlevel% neq 0 exit /b %errorlevel%

del /q build\*.obj 2>nul
echo [+] Derleme basarili: build\Ko4FunPazarSC.exe
exit /b 0
