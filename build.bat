@echo off
rem ViceFixes - build the plugins with MSVC.
rem   build.bat            build\ViceFixes.asi (every fix) and build\<Fix>.asi (each fix on its own)
rem   build.bat <Fix>      only build\<Fix>.asi
rem Needs Visual Studio 2022 (or its Build Tools) with "Desktop development with C++".
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

where cl >nul 2>&1
if not errorlevel 1 goto have_cl
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vswhere
for /f "usebackq delims=" %%I in (`""!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath"`) do if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
:no_vswhere
if not defined VCVARS (
  echo Visual Studio C++ compiler not found. Install Visual Studio 2022 Build Tools with the C++ workload.
  exit /b 1
)
call "%VCVARS%" >nul
:have_cl

set "FLAGS=/nologo /std:c++17 /O2 /EHsc /MT /LD /utf-8 /W4 /WX /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Iexternal\vise\include /Icore /Ifixes"
set "FIXES="
for /f "tokens=2 delims=()" %%F in ('findstr /r /c:"^ *X(" fixes\fixes.inc') do set "FIXES=!FIXES! %%F"

if not "%~1"=="" (
  call :one %~1 || exit /b 1
  exit /b 0
)

set "SRC=core\*.cpp"
for %%F in (%FIXES%) do set "SRC=!SRC! fixes\%%F\*.cpp"
if not exist build\obj\ViceFixes mkdir build\obj\ViceFixes
cl %FLAGS% /Fobuild\obj\ViceFixes\ %SRC% /link user32.lib /IMPLIB:build\obj\ViceFixes\ViceFixes.lib /OUT:build\ViceFixes.asi || exit /b 1
echo Built build\ViceFixes.asi
for %%F in (%FIXES%) do (
  call :one %%F || exit /b 1
)
exit /b 0

:one
if not exist fixes\%1 (
  echo No fix named %1
  exit /b 1
)
if not exist build\obj\%1 mkdir build\obj\%1
cl %FLAGS% /DVF_ONLY=%1 /Fobuild\obj\%1\ core\*.cpp fixes\%1\*.cpp /link user32.lib /IMPLIB:build\obj\%1\%1.lib /OUT:build\%1.asi || exit /b 1
echo Built build\%1.asi
exit /b 0
