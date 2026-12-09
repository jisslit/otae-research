@echo off
setlocal
cd /d "%~dp0"

rem BuildTools 2022 (machine has this instead of VS Community/Professional)
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo [ERROR] vcvars64.bat not found at "%VCVARS%"
    exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 ( echo VCVARS_FAIL & exit /b 1 )

set "WV2=%~dp0WebView2SDK"
if not exist "%WV2%\include\WebView2.h" (
    echo [ERROR] WebView2 SDK missing under "%WV2%"
    exit /b 1
)

set "CFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT"
set "CXXFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /EHsc"

echo [1] core modules
cl %CFLAGS% /c rr_esp.c /Fo:rr_esp.obj || goto fail
cl %CFLAGS% /c rr_game.c /Fo:rr_game.obj || goto fail
cl %CFLAGS% /c rr_mem.c /Fo:rr_mem.obj || goto fail
cl %CFLAGS% /c rr_unity.c /Fo:rr_unity.obj || goto fail
cl %CFLAGS% /c rr_chain.c /Fo:rr_chain.obj || goto fail
cl %CFLAGS% /c rr_draw.c /Fo:rr_draw.obj || goto fail
echo [2] aim / weapon / input
cl %CFLAGS% /c rr_aim.c /Fo:rr_aim.obj || goto fail
cl %CFLAGS% /c rr_silent.c /Fo:rr_silent.obj || goto fail
cl %CFLAGS% /c rr_weapon.c /Fo:rr_weapon.obj || goto fail
cl %CXXFLAGS% /c rr_recoil_input.cpp /Fo:rr_recoil_input.obj || goto fail
echo [3] line of sight
cl %CFLAGS% /c rr_los_geom.c /Fo:rr_los_geom.obj || goto fail
cl %CFLAGS% /c rr_los_capture.c /Fo:rr_los_capture.obj || goto fail
cl %CFLAGS% /c rr_los_runtime.c /Fo:rr_los_runtime.obj || goto fail
cl %CFLAGS% /c rr_los.c /Fo:rr_los.obj || goto fail
echo [4] gpu + webview menu
cl %CXXFLAGS% /c /I "%WV2%\include" gpu.cpp /Fo:gpu.obj || goto fail
cl %CXXFLAGS% /c /I "%WV2%\include" menu_webview.cpp /Fo:menu_webview.obj || goto fail
echo [5] scan helpers
cl %CFLAGS% /c rr_spawn.c /Fo:rr_spawn.obj || goto fail
cl %CFLAGS% /c rr_nodescan.c /Fo:rr_nodescan.obj || goto fail
cl %CFLAGS% /c rr_classscan.c /Fo:rr_classscan.obj || goto fail
cl %CFLAGS% /c rr_find.c /Fo:rr_find.obj || goto fail
echo [6] resources + link
rc /nologo /fo app.res app.rc || goto fail
link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /OUT:RobRunPort.exe rr_esp.obj rr_game.obj rr_mem.obj rr_unity.obj rr_chain.obj rr_draw.obj rr_aim.obj rr_silent.obj rr_weapon.obj rr_recoil_input.obj rr_los_geom.obj rr_los_capture.obj rr_los_runtime.obj rr_los.obj rr_spawn.obj rr_nodescan.obj rr_classscan.obj rr_find.obj gpu.obj menu_webview.obj app.res kernel32.lib user32.lib gdi32.lib comctl32.lib advapi32.lib winmm.lib ole32.lib oleaut32.lib uuid.lib shell32.lib d3d11.lib dxgi.lib d2d1.lib dwrite.lib dcomp.lib d3dcompiler.lib dbghelp.lib /LIBPATH:"%WV2%\lib\x64" WebView2Loader.dll.lib || goto fail

if not exist WebView2Loader.dll copy /Y "%WV2%\lib\x64\WebView2Loader.dll" . >nul
echo.
echo BUILD_OK  -^>  RobRunPort.exe
exit /b 0

:fail
echo BUILD_FAIL
exit /b 1
