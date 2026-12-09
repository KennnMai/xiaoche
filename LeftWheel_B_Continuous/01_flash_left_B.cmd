@echo off
setlocal
cd /d "%~dp0"
set "SDK=D:\RT-ThreadStudio\repo\Extract\Debugger_Support_Packages\RealThread\PyOCD\0.1.3"
set "PYOCD=%SDK%\pyocd.exe"
set "PACK=%SDK%\packs\Keil.STM32F1xx_DFP.2.3.0-small.pack"
set "FW=%~dp0LeftWheel_B_Continuous.hex"
set "RESULT=1"
if not exist "%PYOCD%" goto missing_file
if not exist "%PACK%" goto missing_file
if not exist "%FW%" goto missing_file
certutil.exe -hashfile "%FW%" SHA256 | findstr /i /x /c:"96d84e0d9eb8284fd08f50366fc0f57f82e425d2d18857e07cd5b3e10ad2acd2" >nul
if errorlevel 1 goto wrong_firmware
if not exist "%~dp0logs\" mkdir "%~dp0logs"
:choose_log
set "RUN_ID=%RANDOM%_%RANDOM%"
set "LOG=%~dp0logs\left_B_%RUN_ID%.log"
set "READBACK=%~dp0logs\left_B_%RUN_ID%.bin"
if exist "%LOG%" goto choose_log
if exist "%READBACK%" goto choose_log
set "READBACK_POSIX=%READBACK:\=/%"
echo Target: STM32F103C8. Physical LEFT motor on D157B channel B.
echo Output: PB8 low; PB9 10 kHz / 35 percent PWM. Channel A remains OFF.
echo After power-on: 3-second countdown, then continuous rotation.
echo Disconnect the motors for programming. Keep target board powered.
echo Checking SWD connection...
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "read32 0xE000ED00" > "%LOG%" 2>&1
if errorlevel 1 goto connection_failed
findstr /i /c:"e000ed00:" "%LOG%" >nul
if errorlevel 1 goto connection_failed
echo Programming continuous B-channel test using sector erase...
"%PYOCD%" flash --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --erase sector --format hex "%FW%" >> "%LOG%" 2>&1
if errorlevel 1 goto flash_failed
echo Reading back the complete 1376-byte test image...
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "savemem 0x08000000 0x560 '%READBACK_POSIX%'" >> "%LOG%" 2>&1
if errorlevel 1 goto verify_failed
if not exist "%READBACK%" goto verify_failed
certutil.exe -hashfile "%READBACK%" SHA256 | findstr /i /x /c:"67e2d273e185f4fd8611c51bd3f594f47f70e0fb88fb42cf8cd6933c84d263ca" >nul
if errorlevel 1 goto verify_failed
type "%LOG%"
echo.
echo FLASH AND FULL IMAGE READBACK VERIFIED.
echo Power OFF, reconnect motor B with the drive wheels raised, then power ON.
echo Red baseboard button stops the motor; reset starts a new countdown.
set "RESULT=0"
goto finish
:connection_failed
type "%LOG%"
echo SWD check failed. Flash programming was not started.
goto finish
:flash_failed
type "%LOG%"
echo Flash command failed. Keep motors disconnected and save this log.
goto finish
:verify_failed
type "%LOG%"
echo Readback verification failed. Keep motors disconnected and save this log.
goto finish
:wrong_firmware
echo Firmware SHA-256 does not match this test build. Nothing was programmed.
goto done
:missing_file
echo Required PyOCD, STM32F1 pack, or continuous-test firmware is missing.
goto done
:finish
echo Log: "%LOG%"
:done
echo.
pause
exit /b %RESULT%
