@echo off
chcp 65001 >nul
setlocal EnableDelayedExpansion

echo.
echo  +==========================================================+
echo  ^|  ESP32-S3 Pulse Controller  --  Installer               ^|
echo  ^|                     🔧 ⚙️  🔧                            ^|
echo  +==========================================================+
echo.

set "IDF_PATH=C:\esp\v5.3.2\esp-idf"
if not exist "%IDF_PATH%\export.bat" (
    echo.
    echo  ❌  ERROR: ESP-IDF not found at %IDF_PATH%
    echo       Install ESP-IDF v5.3.2 to that path and re-run.
    goto :fail
)
echo  ✅  ESP-IDF found at %IDF_PATH%

echo.
echo  ┌────────────────────────────────────────────────────┐
echo  ^|  Step 1 / 4  ⚙️   Configure Git settings          ^|
echo  └────────────────────────────────────────────────────┘
git config --global --add safe.directory "%IDF_PATH%" >nul 2>&1
git config --global --add safe.directory * >nul 2>&1
git config --global submodule.shallow true >nul 2>&1
git config --global http.postBuffer 524288000 >nul 2>&1
git config --global http.lowSpeedLimit 1000 >nul 2>&1
git config --global http.lowSpeedTime 60 >nul 2>&1
echo  ✅  Git configured.

echo.
echo  ┌────────────────────────────────────────────────────┐
echo  ^|  Step 2 / 4  🩹  Patch CMake submodule check      ^|
echo  └────────────────────────────────────────────────────┘
set "CMAKE_SUBMOD=%IDF_PATH%\tools\cmake\git_submodules.cmake"
findstr /c:"skipping clone, not required" "%CMAKE_SUBMOD%" >nul 2>&1
if %errorlevel% == 0 (
    echo  ✅  Patch already applied, skipping.
) else (
    powershell -NoProfile -Command "$f='%CMAKE_SUBMOD%'; $c=[System.IO.File]::ReadAllText($f); $c = [regex]::Replace($c, '(?s)message\(STATUS \""""Initialising new submodule.*?endif\(\)', 'message(WARNING \""""Git submodule missing - skipping clone, not required for this target\"""")'); [System.IO.File]::WriteAllText($f, $c);"
    echo  ✅  Patch applied.
)

echo.
echo  ┌────────────────────────────────────────────────────┐
echo  ^|  Step 3 / 4  📦  Clone required submodules        ^|
echo  └────────────────────────────────────────────────────┘
echo  ⏳  This may take a few minutes on first run...
echo.
cd /d "%IDF_PATH%"

call :clone_sub components/heap/tlsf
call :clone_sub components/json/cJSON
call :clone_sub components/lwip/lwip
call :clone_sub components/mbedtls/mbedtls
call :clone_sub components/mqtt/esp-mqtt
call :clone_sub components/spiffs/spiffs
call :clone_sub components/unity/unity
call :clone_sub components/protobuf-c/protobuf-c
call :clone_sub components/openthread/lib

echo.
echo  ┌────────────────────────────────────────────────────┐
echo  ^|  Step 4 / 4  📡  Verify WiFi library commit       ^|
echo  └────────────────────────────────────────────────────┘
set "WIFI_DIR=%IDF_PATH%\components\esp_wifi\lib"
set "WIFI_COMMIT=75710820e86e573220002b3aab4f5e43ad10d4ec"

if not exist "%WIFI_DIR%\.git" (
    echo  ⬇️   Cloning esp_wifi/lib ...
    if exist "%WIFI_DIR%" rd /s /q "%WIFI_DIR%"
    git clone --depth 1 https://github.com/espressif/esp32-wifi-lib.git "%WIFI_DIR%"
    if errorlevel 1 ( echo  ❌  Failed to clone esp_wifi/lib. & goto :fail )
)

cd /d "%WIFI_DIR%"
for /f %%C in ('git rev-parse HEAD 2^>nul') do set "WIFI_CURRENT=%%C"
if /i "!WIFI_CURRENT!" == "%WIFI_COMMIT%" (
    echo  ✅  esp_wifi/lib is on the correct commit.
) else (
    echo  ⚠️   Wrong commit detected!
    echo       Current:  !WIFI_CURRENT!
    echo       Required: %WIFI_COMMIT%
    echo  🔄  Fetching correct commit...
    git fetch --depth 1 origin %WIFI_COMMIT%
    git checkout %WIFI_COMMIT%
    if errorlevel 1 ( echo  ❌  Could not checkout required commit. & goto :fail )
    echo  ✅  esp_wifi/lib updated.
)

echo.
echo  +==========================================================+
echo  ^|  🎉  Installation complete!                              ^|
echo  ^|  👉  Run flash.bat to build, flash and monitor.  🚀     ^|
echo  +==========================================================+
echo.
goto :end

:: ── subroutine ──────────────────────────────────────────────────────────────
:clone_sub
if exist "%IDF_PATH%\%~1\.git" (
    echo  ✅  Already present  ─▶  %~1
) else (
    echo  ⬇️   Cloning %~1 ...
    git submodule update --init --depth 1 %~1
    if errorlevel 1 ( echo  ⚠️   Could not clone %~1 ) else ( echo  ✅  Done   ─▶  %~1 )
)
goto :eof

:fail
echo.
echo  +----------------------------------------------------------+
echo  ^|  ❌  FAILED  -- check the errors above and retry        ^|
echo  +----------------------------------------------------------+
echo.
endlocal
pause
exit /b 1

:end
endlocal
pause
