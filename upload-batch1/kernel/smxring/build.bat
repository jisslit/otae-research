@echo off
setlocal

set WDK=C:\Program Files (x86)\Windows Kits\10
set WDKVER=10.0.22621.0
set MSVC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207
set SRC=%~dp0

set INCLUDE=%WDK%\Include\%WDKVER%\km;%WDK%\Include\%WDKVER%\shared;%WDK%\Include\%WDKVER%\ucrt;%MSVC%\include
set KLIB=%WDK%\Lib\%WDKVER%\km\x64

set CLX=%MSVC%\bin\Hostx64\x64\cl.exe
set LNKX=%MSVC%\bin\Hostx64\x64\link.exe

echo [1/3] clean
del /q "%SRC%*.obj" 2>nul
del /q "%SRC%*.sys" 2>nul

echo [2/3] compile
"%CLX%" /c /nologo /W3 /O2 /GS- /Zl /std:c17 /D_AMD64_ /DAMD64 /D_WIN64 /DWIN32=100 /D_WIN32_WINNT=0x0A00 /DNT /D_WINDOWS /Fd"%SRC%smxring.pdb" /Fo"%SRC%smxring.obj" "%SRC%smxring.c"
if errorlevel 1 goto fail

echo [3/3] link
"%LNKX%" /nologo /DRIVER /SUBSYSTEM:NATIVE /MACHINE:X64 /ENTRY:GsDriverEntry /NODEFAULTLIB /OPT:REF /OPT:ICF /OUT:"%SRC%smxring.sys" "%SRC%smxring.obj" "%KLIB%\ntoskrnl.lib" "%KLIB%\wdmsec.lib" "%KLIB%\BufferOverflowK.lib" "%KLIB%\hal.lib"
if errorlevel 1 goto fail

echo.
echo BUILD OK
dir /b "%SRC%smxring.sys"
exit /b 0

:fail
echo.
echo BUILD FAILED errorlevel=%errorlevel%
exit /b 1
