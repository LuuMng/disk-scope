@echo off
rem test.bat - build and run the unit tests without CMake.
rem CI uses `ctest`; this is the quick local path next to build.bat.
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
if not exist build\tests mkdir build\tests
cl /nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /O2 /MT /DNDEBUG /DUNICODE /D_UNICODE ^
   /I src /Fo:build\tests\ /Fd:build\tests\size_tests.pdb /Fe:build\tests\size_tests.exe ^
   tests\test_main.cpp src\common.cpp src\tree.cpp src\snapshot.cpp src\dupes.cpp src\lang.cpp ^
   bcrypt.lib
if errorlevel 1 (
    set "RC=1"
    popd
    exit /b %RC%
)
build\tests\size_tests.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
