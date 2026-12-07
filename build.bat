@echo off
rem build.bat          release build
rem build.bat asan     AddressSanitizer build (build\size_asan.exe)
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo [size] Visual Studio C++ toolset not found
    exit /b 1
)

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

pushd "%~dp0"
if not exist build mkdir build
set "SRC=src\main.cpp src\common.cpp src\tree.cpp src\mft.cpp src\walk.cpp src\report.cpp src\dupes.cpp src\snapshot.cpp src\lang.cpp"

if /i "%~1"=="gui" goto gui_build
if /i "%~1"=="asan" goto asan_build

cl /nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /O2 /GL /MT /DNDEBUG /DUNICODE /D_UNICODE ^
   /Fo:build\ /Fd:build\size.pdb /Fe:build\size.exe %SRC% ^
   /link /LTCG /OPT:REF /OPT:ICF /PDB:build\size.pdb
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%

:gui_build
rem The WPF front end is a separate .NET project; it just drives size.exe.
dotnet build "%~dp0gui\SizeGui.csproj" -c Release --nologo
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%

:asan_build
if not exist build\asan mkdir build\asan
cl /nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /Od /Zi /MD /fsanitize=address ^
   /DUNICODE /D_UNICODE /Fo:build\asan\ /Fd:build\size_asan.pdb /Fe:build\size_asan.exe %SRC%
set "RC=%ERRORLEVEL%"
for /d %%d in ("%VSDIR%\VC\Tools\MSVC\*") do if exist "%%d\bin\Hostx64\x64\clang_rt.asan_dynamic-x86_64.dll" copy /y "%%d\bin\Hostx64\x64\clang_rt.asan_dynamic-x86_64.dll" build\ >nul 2>&1
for /d %%d in ("%VSDIR%\VC\Tools\MSVC\*") do if exist "%%d\bin\Hostx64\x64\clang_rt.asan_dynamic-x86_64_thunk.dll" copy /y "%%d\bin\Hostx64\x64\clang_rt.asan_dynamic-x86_64_thunk.dll" build\ >nul 2>&1
popd
exit /b %RC%
