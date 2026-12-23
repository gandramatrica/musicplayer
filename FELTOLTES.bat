@echo off
setlocal
set "PORT=%~1"
if "%PORT%"=="" set "PORT=COM11"
set "PY=C:\Users\gaala\.platformio\penv\.espidf-5.5.4\Scripts\python.exe"
set "BIN=%~dp0firmware\esp_brookesia_demo.bin"

if not exist "%PY%" (
  echo Nincs meg a feltolto Python: %PY%
  exit /b 1
)
if not exist "%BIN%" (
  echo Nincs meg a firmware: %BIN%
  exit /b 1
)

echo Feltoltes: %BIN%
echo Port: %PORT%
"%PY%" -m esptool --chip esp32p4 --port %PORT% --baud 460800 --before default_reset --after hard_reset write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x10000 "%BIN%"
exit /b %ERRORLEVEL%
