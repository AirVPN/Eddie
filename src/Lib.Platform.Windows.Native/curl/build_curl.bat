@echo off
rem Build static libcurl (Schannel, HTTP/HTTPS only) for Lib.Platform.Windows.Native.
rem Usage: build_curl.bat <x64|x86> <curl source dir> <build dir>
rem Output: <build dir>\lib\libcurl.lib, to be copied as lib\<arch>\libcurl_a.lib
setlocal
set ARCH=%~1
set SRC=%~2
set OUT=%~3

if "%ARCH%"=="" goto usage
if "%SRC%"=="" goto usage
if "%OUT%"=="" goto usage

for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
if "%VS%"=="" (
	echo Visual Studio with C++ tools not found
	exit /b 1
)
set CMAKE=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set NINJA=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe

if "%ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x64 || exit /b 1
if "%ARCH%"=="x86" call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x64_x86 || exit /b 1

if exist "%OUT%" rmdir /s /q "%OUT%"

"%CMAKE%" -S "%SRC%" -B "%OUT%" -G Ninja -DCMAKE_MAKE_PROGRAM="%NINJA%" ^
 -DCMAKE_BUILD_TYPE=Release ^
 -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DCURL_STATIC_CRT=ON ^
 -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF ^
 -DCURL_USE_PKGCONFIG=OFF ^
 -DCURL_USE_SCHANNEL=ON -DCURL_WINDOWS_SSPI=ON -DENABLE_IPV6=ON -DUSE_WIN32_IDN=ON ^
 -DCURL_ENABLE_NTLM=ON -DCURL_DISABLE_KERBEROS_AUTH=ON -DCURL_DISABLE_NEGOTIATE_AUTH=ON ^
 -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF ^
 -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF ^
 -DCURL_DISABLE_DICT=ON -DCURL_DISABLE_FILE=ON -DCURL_DISABLE_FTP=ON -DCURL_DISABLE_GOPHER=ON ^
 -DCURL_DISABLE_IMAP=ON -DCURL_DISABLE_IPFS=ON -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON ^
 -DCURL_DISABLE_MQTT=ON -DCURL_DISABLE_POP3=ON -DCURL_DISABLE_RTSP=ON -DCURL_DISABLE_SMTP=ON ^
 -DCURL_DISABLE_TELNET=ON -DCURL_DISABLE_TFTP=ON -DCURL_DISABLE_WEBSOCKETS=ON ^
 || exit /b 1

"%CMAKE%" --build "%OUT%" || exit /b 1
exit /b 0

:usage
echo Usage: build_curl.bat ^<x64^|x86^> ^<curl source dir^> ^<build dir^>
exit /b 1
