@echo off
setlocal
cd /d "%~dp0"
set "SDK=D:\RT-ThreadStudio\repo\Extract\Debugger_Support_Packages\RealThread\PyOCD\0.1.3"
set "PYOCD=%SDK%\pyocd.exe"
set "PACK=%SDK%\packs\Keil.STM32F1xx_DFP.2.3.0-small.pack"
set "FW=%~dp0Car_V23_Race_PA12.hex"
set "RESULT=1"
if not exist "%PYOCD%" goto missing_file
if not exist "%PACK%" goto missing_file
if not exist "%FW%" goto missing_file
certutil.exe -hashfile "%FW%" SHA256 | findstr /i /x /c:"a5a0a0f8ce21d7acdc743fca98d21a037cbab70cbde35051b9da3d6847182fd4" >nul
if errorlevel 1 goto wrong_firmware
if not exist "%~dp0logs\" mkdir "%~dp0logs"
:choose_log
set "LOG=%~dp0logs\flash_%RANDOM%_%RANDOM%.log"
if exist "%LOG%" goto choose_log
echo Target: STM32F103C8. Firmware: Car_V23_Race_PA12.hex.
echo Keep the motors disconnected. The target must have a verified power supply.
echo Checking the SWD connection before programming...
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "read32 0xE000ED00" > "%LOG%" 2>&1
if errorlevel 1 goto connection_failed
findstr /i /c:"e000ed00:" "%LOG%" >nul
if errorlevel 1 goto connection_failed
echo SWD connected. Programming the PA12 firmware using sector erase...
"%PYOCD%" flash --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --erase sector --format hex "%FW%" >> "%LOG%" 2>&1
if errorlevel 1 goto flash_failed
type "%LOG%"
echo.
echo FLASH COMMAND COMPLETED SUCCESSFULLY. Save this log.
set "RESULT=0"
goto finish
:connection_failed
type "%LOG%"
echo.
echo SWD connection check failed. Flash programming was not started.
goto finish
:flash_failed
type "%LOG%"
echo.
echo FLASH COMMAND FAILED. Keep this log. Do not retry repeatedly.
goto finish
:wrong_firmware
echo Firmware SHA-256 does not match the handover package. Nothing was programmed.
goto done
:missing_file
echo Required PyOCD executable, STM32F1 pack, or PA12 firmware is missing.
echo "%PYOCD%"
echo "%PACK%"
echo "%FW%"
goto done
:finish
echo Log: "%LOG%"
:done
echo.
pause
exit /b %RESULT%
