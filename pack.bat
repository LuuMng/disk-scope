@echo off
rem Builds a self-contained, redistributable package in dist\ and zips it.
setlocal
cd /d "%~dp0"

set "VERSION=1.1.1"
set "PKG=Size-%VERSION%-win-x64"

echo === [1/4] Building CLI (static CRT) ===
call build.bat
if errorlevel 1 goto fail

echo === [2/4] Publishing GUI (self-contained, single file) ===
if exist "dist" rmdir /s /q "dist"
dotnet publish "gui\SizeGui.csproj" -c Release -r win-x64 --self-contained true ^
    -p:PublishSingleFile=true ^
    -p:IncludeNativeLibrariesForSelfExtract=true ^
    -p:EnableCompressionInSingleFile=true ^
    -p:DebugType=none ^
    -o "dist"
if errorlevel 1 goto fail

echo === [3/4] Assembling ===
copy /y "build\size.exe" "dist\size.exe" >nul
copy /y "README.md" "dist\README.md" >nul
copy /y "README.zh-CN.md" "dist\README.zh-CN.md" >nul
if not exist "dist\docs" mkdir "dist\docs"
copy /y "docs\screenshot.png" "dist\docs\screenshot.png" >nul
if not exist "dist\SizeGui.exe" goto fail

echo === [4/4] Zipping ===
if exist "%PKG%.zip" del /q "%PKG%.zip"
powershell -NoProfile -Command "Compress-Archive -Path 'dist\*' -DestinationPath '%PKG%.zip' -CompressionLevel Optimal"
if errorlevel 1 goto fail

echo.
echo Package ready: %PKG%.zip
for %%F in ("%PKG%.zip") do echo Size: %%~zF bytes
echo Contents of dist\:
dir /b "dist"
exit /b 0

:fail
echo.
echo BUILD FAILED
exit /b 1
