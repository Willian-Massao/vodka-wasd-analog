@echo off
rem Compila wasd_analog.dll (x64) com Zig. Defina ZIG_EXE ou tenha "zig" no PATH.
cd /d "%~dp0"
set "ZIG=%ZIG_EXE%"
if "%ZIG%"=="" set "ZIG=zig"
"%ZIG%" c++ -target x86_64-windows-gnu -shared -O2 -std=c++17 wasd_analog.cpp -o wasd_analog.dll -lhid -lsetupapi -luser32 -lkernel32
if errorlevel 1 exit /b 1
echo OK: wasd_analog.dll gerado em %~dp0
if defined VODKA_MODS (
  if not exist "%VODKA_MODS%" mkdir "%VODKA_MODS%"
  copy /y wasd_analog.dll "%VODKA_MODS%\wasd_analog.dll" >nul && echo Copiado para %VODKA_MODS%
)
