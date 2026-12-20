@echo off
setlocal
cd /d "%~dp0"

if not exist bin mkdir bin
if not exist bin\Release mkdir bin\Release

taskkill /F /IM BatteryMonitor.exe >nul 2>nul
taskkill /F /IM RapooTray.exe >nul 2>nul
taskkill /F /IM rapoo-tray.exe >nul 2>nul

where g++ >nul 2>nul
if %ERRORLEVEL% neq 0 (
    if exist "%LOCALAPPDATA%\Programs\w64devkit\bin\g++.exe" (
        set "PATH=%LOCALAPPDATA%\Programs\w64devkit\bin;%PATH%"
    )
)

if "%DOTNET_ROOT%"=="" (
    if exist "%LOCALAPPDATA%\Microsoft\dotnet" (
        set "DOTNET_ROOT=%LOCALAPPDATA%\Microsoft\dotnet"
    )
)
if exist "%DOTNET_ROOT%" (
    set "PATH=%DOTNET_ROOT%;%PATH%"
)

echo ========================================================
echo   Building Battery Monitor (WinUI 3 + Native C++ HID Core)
echo ========================================================

echo [1/4] Compiling Native C++ Hardware Telemetry Core (rapoo_core.dll) ...
g++ -shared -o bin\rapoo_core.dll src\rapoo_core.cpp src\device_manager.cpp src\rapoo_protocol.cpp src\taskbar_bar.cpp -O2 -std=c++17 -lhid -lsetupapi -lgdiplus -ldwrite -ldwmapi -lcomctl32 -luser32 -lgdi32 -ladvapi32 -static-libgcc -static-libstdc++
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to compile rapoo_core.dll
    exit /b 1
)
copy /y bin\rapoo_core.dll bin\Release\rapoo_core.dll >nul
if exist "bin\rapoo-tray.exe" del /f /q "bin\rapoo-tray.exe"
if exist "bin\Release\RapooTray.exe" del /f /q "bin\Release\RapooTray.exe"

echo [2/4] Publishing Self-Contained WinUI 3 App (bin\Release\BatteryMonitor.exe) ...
dotnet publish -c Release -r win-x64 --self-contained true -o "bin\Release"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to publish WinUI 3 project.
    exit /b 1
)

echo [3/4] Signing Release binaries (Authenticode) ...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\sign_release.ps1" -ReleaseDir "%~dp0bin\Release" -CreateDevCertIfMissing
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to sign or verify the Release binaries.
    exit /b 1
)

echo [4/4] Restoring Medium integrity level on Release executables ...
icacls "bin\Release\BatteryMonitor.exe" /setintegritylevel Medium >nul
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to set Medium integrity level on BatteryMonitor.exe.
    exit /b 1
)
icacls "bin\Release\rapoo_core.dll" /setintegritylevel Medium >nul
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to set Medium integrity level on rapoo_core.dll.
    exit /b 1
)

echo.
echo ========================================================
echo   [SUCCESS] Build completed! (100%% Portable / Self-Contained)
echo   Output Executable: bin\Release\BatteryMonitor.exe
echo ========================================================
