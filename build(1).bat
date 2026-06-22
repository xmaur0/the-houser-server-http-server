@echo off
setlocal enabledelayedexpansion
title Houser Server - Build

echo ============================================================
echo   THE HOUSER SERVER - Build Automatico
echo ============================================================
echo.

REM ── Pasta onde este .bat esta ───────────────────────────────
set BAT_DIR=%~dp0

REM ── Procura g++ - primeiro local (bin\ ao lado do .bat) ─────
set GPP=
if exist "%BAT_DIR%bin\g++.exe" (
    set GPP=%BAT_DIR%bin\g++.exe
    echo [OK] g++ encontrado localmente: !GPP!
    goto :gpp_found
)

REM ── Procura no PATH ─────────────────────────────────────────
where g++ >nul 2>&1
if not errorlevel 1 (
    set GPP=g++
    echo [OK] g++ encontrado no PATH.
    goto :gpp_found
)

REM ── Procura nas pastas comuns ────────────────────────────────
echo [INFO] Procurando MinGW em locais conhecidos...
for %%P in (
    "C:\mingw64\bin\g++.exe"
    "C:\mingw32\bin\g++.exe"
    "C:\MinGW\bin\g++.exe"
    "C:\MinGW64\bin\g++.exe"
    "C:\msys64\mingw64\bin\g++.exe"
    "C:\msys64\ucrt64\bin\g++.exe"
    "C:\msys64\mingw32\bin\g++.exe"
    "C:\msys32\mingw64\bin\g++.exe"
    "C:\TDM-GCC-64\bin\g++.exe"
    "C:\TDM-GCC-32\bin\g++.exe"
    "C:\tools\mingw64\bin\g++.exe"
    "%LOCALAPPDATA%\Programs\mingw64\bin\g++.exe"
    "%USERPROFILE%\mingw64\bin\g++.exe"
    "%USERPROFILE%\scoop\apps\mingw\current\bin\g++.exe"
) do (
    if exist %%P (
        set GPP=%%P
        echo [OK] Encontrado: %%P
        goto :gpp_found
    )
)

echo.
echo [ERRO] MinGW nao encontrado.
echo.
echo Instale uma dessas opcoes e rode novamente:
echo.
echo  1) TDM-GCC (instalador simples, recomendado):
echo     https://jmeubank.github.io/tdm-gcc/download/
echo.
echo  2) Extraia o MinGW em C:\mingw64 e rode novamente.
echo     https://github.com/niXman/mingw-builds-binaries/releases
echo     Arquivo: x86_64-13.2.0-release-win32-seh-msvcrt-rt_v11-rev0.7z
echo.
echo  3) OU coloque a pasta bin\ do MinGW ao lado deste build.bat
echo     (ex: se este bat esta em C:\houser\, coloque o g++.exe em C:\houser\bin\)
echo.
pause
exit /b 1

:gpp_found

REM ── Verifica curl ───────────────────────────────────────────
set CURL=
where curl >nul 2>&1
if not errorlevel 1 ( set CURL=curl & goto :curl_found )
if exist "%SystemRoot%\System32\curl.exe" ( set CURL=%SystemRoot%\System32\curl.exe & goto :curl_found )
echo [ERRO] curl nao encontrado. Necessario Windows 10 1803+.
pause & exit /b 1

:curl_found
echo [OK] curl encontrado.
echo.

REM ── Baixa dependencias ──────────────────────────────────────
REM Apaga httplib antiga
if exist "%BAT_DIR%httplib.h" del "%BAT_DIR%httplib.h"

echo [1/3] Baixando httplib.h ...
%CURL% -L --progress-bar -o "%BAT_DIR%httplib.h" "https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.14.3/httplib.h"
if errorlevel 1 ( echo [ERRO] Falha httplib.h & pause & exit /b 1 )

REM ── Patch: remove blocos SSL do httplib.h ───────────────────
echo [1/3] Aplicando patch SSL ...
powershell -NoProfile -ExecutionPolicy Bypass -File "%BAT_DIR%patch_httplib.ps1" "%BAT_DIR%httplib.h"
if errorlevel 1 ( echo [ERRO] Patch falhou & pause & exit /b 1 )
echo [OK] httplib.h pronto.

if not exist "%BAT_DIR%json.hpp" (
    echo [2/3] Baixando json.hpp ...
    %CURL% -L --progress-bar -o "%BAT_DIR%json.hpp" "https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp"
    if errorlevel 1 ( echo [ERRO] Falha json.hpp & pause & exit /b 1 )
    echo [OK] json.hpp baixado.
) else ( echo [2/3] json.hpp ja existe. )

if not exist "%BAT_DIR%mini\ini.h" (
    echo [3/3] Baixando mini/ini.h ...
    if not exist "%BAT_DIR%mini" mkdir "%BAT_DIR%mini"
    %CURL% -L --progress-bar -o "%BAT_DIR%mini\ini.h" "https://raw.githubusercontent.com/metayeti/mINI/0.9.15/src/mini/ini.h"
    if errorlevel 1 ( echo [ERRO] Falha mini/ini.h & pause & exit /b 1 )
    echo [OK] mini/ini.h baixado.
) else ( echo [3/3] mini/ini.h ja existe. )

echo.
echo [BUILD] Compilando HouserServer.exe ...
echo         (pode levar 30-90 segundos na primeira vez)
echo.

REM ── Garante que a pasta bin do compilador esta no PATH ───────
for %%F in ("!GPP!") do set "GPP_BIN=%%~dpF"
set "PATH=!GPP_BIN!;%PATH%"

REM ── Compila o resource (icone) ────────────────────────────────
set "RES_ARG="
if exist "%BAT_DIR%icone.ico" (
    echo [RES] Compilando resource de icone...
    copy /Y "%BAT_DIR%icone.ico" "%TEMP%\houser_icon.ico" >nul
    copy /Y "%BAT_DIR%houser.rc" "%TEMP%\houser_icon.rc"  >nul
    windres "%TEMP%\houser_icon.rc" -O coff -o "%TEMP%\houser_icon.res"
    if errorlevel 1 (
        echo [AVISO] windres falhou, compilando sem icone customizado...
    ) else (
        set "RES_ARG=%TEMP%\houser_icon.res"
        echo [OK] Resource compilado.
    )
) else (
    echo [AVISO] icone.ico nao encontrado, usando icone padrao.
)

"!GPP!" -std=c++20 -O2 ^
    -DUNICODE -D_UNICODE ^
    -DWIN32_LEAN_AND_MEAN -DNOMINMAX ^
    -D_WIN32_WINNT=0x0600 ^
    -DCPPHTTPLIB_OPENSSL_SUPPORT=0 ^
    -UCPPHTTPLIB_OPENSSL_SUPPORT ^
    -UHAVE_OPENSSL ^
    -UOPENSSL_FOUND ^
    -I"%BAT_DIR%." ^
    -o "%BAT_DIR%HouserServer.exe" "%BAT_DIR%houser.cpp" "!RES_ARG!" ^
    -lws2_32 -lwininet -lcomctl32 -lcomdlg32 -lshell32 -lgdi32 -lole32 -luuid ^
    -mwindows -static-libgcc -static-libstdc++

if errorlevel 1 (
    echo.
    echo [ERRO] Falha na compilacao. Veja as mensagens acima.
    pause & exit /b 1
)

echo.
echo ============================================================
echo   [OK] HouserServer.exe gerado com sucesso!
echo ============================================================
echo.
set /p RUNOW=Executar agora? (S/N): 
if /i "!RUNOW!"=="S" start "" "%BAT_DIR%HouserServer.exe"
pause
