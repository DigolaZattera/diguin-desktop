@echo off
rem Diguin Desktop 2 - compilacao (MSVC Build Tools 2022 + Windows SDK)
rem   build.cmd            compila em modo rapido (desenvolvimento)
rem   build.cmd release    compila otimizado (LTCG) para distribuir
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :needtools
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS goto :needtools
if not defined VSCMD_VER call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if errorlevel 1 exit /b 1

set VSLANG=1033
set "OUT=build\dev"
set "OPT=/O2"
set "LOPT=/OPT:REF,ICF /INCREMENTAL:NO"
set "DIST=0"
if /i "%~1"=="release" (
    set "OUT=build\release"
    set "OPT=/O2 /GL /Gw /Gy"
    set "LOPT=/LTCG /OPT:REF,ICF /INCREMENTAL:NO"
    set "DIST=1"
)
if not exist "%OUT%" mkdir "%OUT%"
if not exist dist mkdir dist

set CFLAGS=/nologo /std:c++20 /MT /EHsc /W3 /permissive- /utf-8 /Zc:__cplusplus /bigobj /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /D_CRT_SECURE_NO_WARNINGS %OPT% /Isrc

rc /nologo /fo "%OUT%\app.res" res\app.rc || exit /b 1

rem cabecalho pre-compilado: so recompila quando pch.h muda
set "NEEDPCH=1"
if exist "%OUT%\pch.pch" (
    for /f %%r in ('powershell -NoProfile -Command "if ((Get-Item '%OUT%\pch.pch').LastWriteTime -gt (Get-Item 'src\pch.h').LastWriteTime) { 0 } else { 1 }"') do set "NEEDPCH=%%r"
)
if "%NEEDPCH%"=="1" (
    cl %CFLAGS% /c /Ycpch.h /Fp"%OUT%\pch.pch" /Fo"%OUT%\pch.obj" src\pch\pch.cpp || exit /b 1
)

cl %CFLAGS% /c /MP /Yupch.h /Fp"%OUT%\pch.pch" /Fo"%OUT%\\" src\*.cpp || exit /b 1

rem o .map fica na pasta de build: serve para localizar o endereco gravado em travamentos.log
link /nologo /OUT:"%OUT%\Diguin.exe" /MAP:"%OUT%\Diguin.map" /SUBSYSTEM:WINDOWS %LOPT% /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA ^
    /MANIFEST:EMBED /MANIFESTINPUT:res\app.manifest ^
    "%OUT%\*.obj" "%OUT%\app.res" ^
    kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib shlwapi.lib ole32.lib oleaut32.lib uuid.lib propsys.lib ^
    dwmapi.lib shcore.lib psapi.lib powrprof.lib iphlpapi.lib wlanapi.lib version.lib imm32.lib ^
    d3d11.lib dxgi.lib d2d1.lib dwrite.lib dxguid.lib windowscodecs.lib CoreMessaging.lib windowsapp.lib dxva2.lib wtsapi32.lib winhttp.lib bcrypt.lib || exit /b 1

if "%DIST%"=="1" (
    copy /y "%OUT%\Diguin.exe" "dist\Diguin.exe" >nul || exit /b 1
    echo OK: dist\Diguin.exe
) else (
    echo OK: %OUT%\Diguin.exe
)
exit /b 0

:needtools
echo Instale o Visual Studio Build Tools 2022 (Desenvolvimento para desktop com C++) e o Windows 11 SDK.
exit /b 1
