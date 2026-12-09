@echo off
REM Build the spoofer kernel driver (stealth variant) with the known-good WDK 22621 toolset.
setlocal

set "WDK=C:\Program Files (x86)\Windows Kits\10"
set "WDKVER=10.0.22621.0"
set "MSVC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207"
set "SRC=%~dp0"

set "INCLUDE=%WDK%\Include\%WDKVER%\km;%WDK%\Include\%WDKVER%\shared;%WDK%\Include\%WDKVER%\ucrt;%MSVC%\include"
set "KLIB=%WDK%\Lib\%WDKVER%\km\x64"
set "CLX=%MSVC%\bin\Hostx64\x64\cl.exe"
set "LNKX=%MSVC%\bin\Hostx64\x64\link.exe"

if not exist "%CLX%" (
    echo [ERROR] cl.exe not found at "%CLX%"
    exit /b 1
)
if not exist "%WDK%\Include\%WDKVER%\km\ntddk.h" (
    echo [ERROR] WDK %WDKVER% km headers not found
    exit /b 1
)

echo [1/3] clean
del /q "%SRC%*.obj" 2>nul
del /q "%SRC%rsfilter.sys" 2>nul

echo [2/3] compile
set CFLAGS=/c /nologo /W3 /O2 /GS- /Zl /std:c17 /DNTSTRSAFE_LIB /D_AMD64_ /DAMD64 /D_WIN64 /DWIN32=100 /D_WIN32_WINNT=0x0A00 /DNT /D_WINDOWS
for %%F in (main.c disk.c firmware.c gpu.c nic.c smbios.c wmi.c) do (
    echo   %%F
    "%CLX%" %CFLAGS% /Fd"%SRC%rsfilter.pdb" /Fo"%SRC%%%~nF.obj" "%SRC%%%F" || goto fail
)

echo [3/3] link
"%LNKX%" /nologo /DRIVER /SUBSYSTEM:NATIVE /MACHINE:X64 /ENTRY:GsDriverEntry /NODEFAULTLIB /OPT:REF /OPT:ICF ^
    /OUT:"%SRC%rsfilter.sys" "%SRC%main.obj" "%SRC%disk.obj" "%SRC%firmware.obj" "%SRC%gpu.obj" ^
    "%SRC%nic.obj" "%SRC%smbios.obj" "%SRC%wmi.obj" ^
    "%KLIB%\ntoskrnl.lib" "%KLIB%\wdmsec.lib" "%KLIB%\BufferOverflowK.lib" "%KLIB%\hal.lib" "%KLIB%\ntstrsafe.lib" "%KLIB%\libcntpr.lib" || goto fail

echo [OK] Built "%SRC%rsfilter.sys"
dir /b "%SRC%rsfilter.sys"
exit /b 0

:fail
echo BUILD_FAIL
exit /b 1
