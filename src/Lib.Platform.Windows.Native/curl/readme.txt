Static libcurl for Lib.Platform.Windows.Native

Latest: 8.23.0 2026/11/03

Download curl-*.zip and curl-*.zip.asc from https://curl.se/download/
Verify the signature (key of Daniel Stenberg, https://daniel.haxx.se/mykey.asc)
Extract the zip

From a normal command prompt (the script sets up the Visual Studio environment):
build_curl.bat x64 <curl source dir> <build dir x64>
build_curl.bat x86 <curl source dir> <build dir x86>

The configure step must print:
-- Protocols: http https
-- Enabled SSL backends: Schannel
and Features must include NTLM and SSPI.

Copy <curl source dir>\include\curl\*.h
in \src\Lib.Platform.Windows.Native\curl\include\curl\

Copy <build dir x64>\lib\libcurl.lib
as \src\Lib.Platform.Windows.Native\curl\lib\x64\libcurl_a.lib

Copy <build dir x86>\lib\libcurl.lib
as \src\Lib.Platform.Windows.Native\curl\lib\x86\libcurl_a.lib

System libraries required by libcurl are listed in <build dir>\libcurl.pc (Libs.private),
and must match the #pragma comment(lib, ...) lines in src\main.cpp.
