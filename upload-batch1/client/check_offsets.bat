@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
for %%T in (offsets_test target_state_test documented_links_test) do (
    cl /nologo /std:c11 /W3 /O2 /MT %%T.c /Fe:%%T.exe
    if errorlevel 1 exit /b 1
    %%T.exe
    if errorlevel 1 exit /b 1
)
exit /b 0
