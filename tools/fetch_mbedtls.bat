@echo off
rem ---------------------------------------------------------------------------
rem fetch_mbedtls.bat -- download and build Mbed TLS 2.28.9 for Win7 x86.
rem
rem Usage:   tools\fetch_mbedtls.bat
rem
rem Produces:  vendor\mbedtls-2.28.9\library\libmbedtls.a
rem             vendor\mbedtls-2.28.9\library\libmbedx509.a
rem             vendor\mbedtls-2.28.9\library\libmbedcrypto.a
rem ---------------------------------------------------------------------------
setlocal

set HERE=%~dp0
set ROOT=%HERE%..
set VENDOR=%ROOT%\vendor
set MBED=%VENDOR%\mbedtls-2.28.9
set URL=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-2.28.9/mbedtls-2.28.9.tar.bz2
set TARBALL=%VENDOR%\mbedtls-2.28.9.tar.bz2

rem --- locate a 32-bit mingw toolchain ---------------------------------------
set GCC=
set MAKE=
set AR=

if exist "D:\DevTools\mingw32\mingw32\bin\gcc.exe" set GCC=D:\DevTools\mingw32\mingw32\bin\gcc.exe
if not defined GCC if exist "C:\mingw32\bin\gcc.exe" set GCC=C:\mingw32\bin\gcc.exe
if not defined GCC if exist "C:\msys64\mingw32\bin\gcc.exe" set GCC=C:\msys64\mingw32\bin\gcc.exe

if exist "D:\DevTools\mingw32\mingw32\bin\mingw32-make.exe" set MAKE=D:\DevTools\mingw32\mingw32\bin\mingw32-make.exe
if not defined MAKE if exist "C:\mingw32\bin\mingw32-make.exe" set MAKE=C:\mingw32\bin\mingw32-make.exe
if not defined MAKE if exist "C:\msys64\mingw32\bin\mingw32-make.exe" set MAKE=C:\msys64\mingw32\bin\mingw32-make.exe

if exist "D:\DevTools\mingw32\mingw32\bin\ar.exe" set AR=D:\DevTools\mingw32\mingw32\bin\ar.exe
if not defined AR if exist "C:\mingw32\bin\ar.exe" set AR=C:\mingw32\bin\ar.exe
if not defined AR if exist "C:\msys64\mingw32\bin\ar.exe" set AR=C:\msys64\mingw32\bin\ar.exe

if not defined GCC (
    echo [ERROR] gcc.exe not found.
    echo         Edit this script and point it at your WinLibs i686 MSVCRT install.
    exit /b 1
)
if not defined MAKE (
    echo [ERROR] mingw32-make.exe not found.
    exit /b 1
)
if not defined AR (
    echo [ERROR] ar.exe not found.
    exit /b 1
)
echo [OK] gcc  = %GCC%
echo [OK] make = %MAKE%
echo [OK] ar   = %AR%

if not exist "%VENDOR%" mkdir "%VENDOR%"

rem --- download ---------------------------------------------------------------
if not exist "%TARBALL%" (
    echo [..] downloading %URL%
    powershell -NoProfile -Command "$ProgressPreference='SilentlyContinue'; try { Invoke-WebRequest -Uri '%URL%' -OutFile '%TARBALL%' -UseBasicParsing; 'DL_OK' } catch { 'DL_FAIL ' + $_.Exception.Message }"
)
if not exist "%TARBALL%" (
    echo [ERROR] download failed -- fetch it manually into %VENDOR%
    exit /b 1
)

rem --- extract ----------------------------------------------------------------
if not exist "%MBED%\library\Makefile" (
    echo [..] extracting
    tar -xjf "%TARBALL%" -C "%VENDOR%"
)
if not exist "%MBED%\library\Makefile" (
    echo [ERROR] extract failed -- %MBED%\library\Makefile not found
    exit /b 1
)

rem --- build the three static libraries ---------------------------------------
echo [..] building static libraries (i686)
pushd "%MBED%\library"
"%MAKE%" CC="%GCC%" CFLAGS="-O2 -m32" AR="%AR%" clean
"%MAKE%" CC="%GCC%" CFLAGS="-O2 -m32" AR="%AR%"
popd

if not exist "%MBED%\library\libmbedtls.a" (
    echo [ERROR] libmbedtls.a was not produced
    exit /b 1
)
echo [OK] libraries ready in %MBED%\library
echo [..] next: python tools\gen_cacert.py  then  build.bat
exit /b 0
