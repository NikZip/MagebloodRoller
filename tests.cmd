@echo off
setlocal
cd /d "%~dp0"
set "VC=%CD%\tools\VC\Tools\MSVC\14.44.35207"
set "KIT=%CD%\tools\c"
set "INC=%KIT%\Include\10.0.28000.0"
if not exist "%VC%\bin\Hostx64\x64\cl.exe" goto developer
set "PATH=%VC%\bin\Hostx64\x64;%PATH%"
set "INCLUDE=%VC%\include;%INC%\ucrt;%INC%\shared;%INC%\um;%INC%\winrt;%INC%\cppwinrt;%CD%\sdk\POEFixer;%CD%\src"
set "LIB=%VC%\lib\x64;%KIT%\um\x64;%KIT%\ucrt\x64"
goto build
:developer
if not defined VCToolsInstallDir (echo Use the x64 Native Tools Command Prompt for VS 2022 & exit /b 1)
set "INCLUDE=%CD%\sdk\POEFixer;%CD%\src;%INCLUDE%"
:build
if not exist tmp mkdir tmp
set "TMP=%CD%\tmp"
set "TEMP=%TMP%"
cl /nologo /std:c++20 /utf-8 /EHsc /MD /O2 /DNDEBUG /D_WINDOWS /D_CRT_SECURE_NO_WARNINGS /Fotmp\ tests\Tests.cpp /link /OUT:tmp\tests.exe winhttp.lib WindowsApp.lib
if errorlevel 1 exit /b 1
tmp\tests.exe
exit /b %ERRORLEVEL%