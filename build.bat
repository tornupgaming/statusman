@echo off
REM Build script for statusman

echo Cleaning old build...
if exist build rmdir /s /q build
if exist dist rmdir /s /q dist

echo Configuring with CMake...
cmake -B build -G "Visual Studio 18 2026"
if errorlevel 1 (
    echo CMake configuration failed!
    exit /b 1
)

echo Building Release configuration...
"%ProgramFiles(x86)%\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe" build\Statusman.slnx /p:Configuration=Release /v:minimal
if errorlevel 1 (
    echo Build failed!
    exit /b 1
)

echo.
echo Build successful!
mkdir dist 2>nul
copy /y build\Release\statusman.exe dist\statusman.exe >nul

echo.
echo Output: dist\statusman.exe
for %%A in (dist\statusman.exe) do echo Size: %%~zA bytes
