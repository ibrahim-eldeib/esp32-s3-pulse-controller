@echo off
chcp 65001 >nul
setlocal EnableDelayedExpansion

echo.
echo  +==========================================================+
echo  ^|  ESP32-S3 Pulse Controller  --  Build ^& Flash           ^|
echo  ^|                     ⚡ 🚀 ⚡                             ^|
echo  +==========================================================+
echo.

set "IDF_PATH=C:\esp\v5.3.2\esp-idf"
set "PROJECT_DIR=C:\Users\hiiim\Desktop\ESP-Project"

if not exist "%IDF_PATH%\export.bat" (
    echo.
    echo  ❌  ERROR: ESP-IDF not found at %IDF_PATH%
    echo       Run install.bat first!
    goto :fail
)

echo  🔌  Available serial ports:
for /f "tokens=1 delims=:" %%P in ('mode 2^>nul ^| findstr /i "COM"') do (
    echo       📌 %%P
)
echo.

set /p "COM_PORT=  👉  Enter COM port (e.g. COM3): "
if "!COM_PORT!" == "" (
    echo  ❌  No COM port entered.
    goto :fail
)
for /f "usebackq delims=" %%U in (`powershell -noprofile -command "'!COM_PORT!'.ToUpper()"`) do set "COM_PORT=%%U"
echo.

echo  🎯  Target board:
echo.
echo       [1]  🏭 Production    (GPIO 21/26/27  --  real hardware)
echo       [2]  🧪 Test board    (GPIO 21/4/5    --  Ibrahim ESP32-S3-N16R8)
echo.
set /p "BOARD_CHOICE=  👉  Enter choice (1 or 2): "
echo.

set "BOARD_FLAG="
set "BOARD_LABEL=Production"
if "!BOARD_CHOICE!" == "2" (
    set "BOARD_FLAG=-DIBRAHIM_TESTBOARD=1"
    set "BOARD_LABEL=Test board (Ibrahim N16R8)"
) else if "!BOARD_CHOICE!" == "1" (
    set "BOARD_FLAG="
    set "BOARD_LABEL=Production"
) else (
    echo  ❌  Invalid board choice. Please enter 1 or 2.
    goto :fail
)
echo  📋  Board: !BOARD_LABEL!
echo.

echo  🛠️   Build type:
echo.
echo       [1]  ⚡ Incremental  (fast - only changed files)
echo       [2]  🧹 Clean        (full rebuild from scratch)
echo.
set /p "BUILD_CHOICE=  👉  Enter choice (1 or 2): "
echo.

if "!BUILD_CHOICE!" == "1" (
    echo  ⚡ Incremental build  ─▶  flash  ─▶  monitor  on !COM_PORT!  [!BOARD_LABEL!]
    echo  ℹ️  Press Ctrl+] then Ctrl+C to exit the serial monitor.
    echo.
    cmd /c "call %IDF_PATH%\export.bat && cd /d %PROJECT_DIR% && idf.py !BOARD_FLAG! -p %COM_PORT% flash && idf.py -p %COM_PORT% monitor"
) else if "!BUILD_CHOICE!" == "2" (
    echo  🧹 Clean build  ─▶  flash  ─▶  monitor  on !COM_PORT!  [!BOARD_LABEL!]
    echo  ℹ️  Press Ctrl+] then Ctrl+C to exit the serial monitor.
    echo  🗑️  Removing build directory...
    if exist "%PROJECT_DIR%\build" rmdir /s /q "%PROJECT_DIR%\build"
    echo.
    cmd /c "call %IDF_PATH%\export.bat && cd /d %PROJECT_DIR% && idf.py !BOARD_FLAG! -p %COM_PORT% flash && idf.py -p %COM_PORT% monitor"
) else (
    echo  ❌  Invalid build choice. Please enter 1 or 2.
    goto :fail
)

if errorlevel 1 (
    echo.
    echo  ❌  Something went wrong!
    echo       Check that the device is connected and the COM port is correct.
    goto :fail
)
goto :end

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
echo.
echo  +----------------------------------------------------------+
echo  ^|  ✅  All done!  Monitor session ended.  Great work! 🎉  ^|
echo  +----------------------------------------------------------+
echo.
endlocal
