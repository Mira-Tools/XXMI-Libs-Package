@echo off
rem Run from a developer prompt of Visual Studio 2022, x64.
cd /d "%~dp0"
if not exist obj mkdir obj
set CRC=..\..\ThirdPartyLibs\CRC32C
set FLAGS=/nologo /std:c++20 /O2 /EHsc /MT /DCRC32C_STATIC /I %CRC%
cl %FLAGS% bench.cpp %CRC%\crc32c.cpp /Fo:obj\ /Fe:bench.exe /link user32.lib d3dcompiler.lib dbghelp.lib psapi.lib || exit /b 1
cl %FLAGS% gen.cpp %CRC%\crc32c.cpp /Fo:obj\ /Fe:gen.exe || exit /b 1
