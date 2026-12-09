@echo off
setlocal
cd /d "%~dp0"
set "SDK=D:\RT-ThreadStudio\repo\Extract\Debugger_Support_Packages\RealThread\PyOCD\0.1.3"
set "PYOCD=%SDK%\pyocd.exe"
set "PACK=%SDK%\packs\Keil.STM32F1xx_DFP.2.3.0-small.pack"
set "FW=%~dp0Car_V23_PA12_PWMFix.hex"
set "RESULT=1"
if not exist "%PYOCD%" goto missing_file
if not exist "%PACK%" goto missing_file
if not exist "%FW%" goto missing_file
certutil.exe -hashfile "%FW%" SHA256 | findstr /i /x /c:"2853dde5acb42c45acbfaf102912d6c081d46313314a2205c89050960a6d5dad" >nul
if errorlevel 1 goto wrong_firmware
if not exist "%~dp0logs\" mkdir "%~dp0logs"
:choose_log
set "RUN_ID=%RANDOM%_%RANDOM%"
set "LOG=%~dp0logs\pwm_fix_%RUN_ID%.log"
set "READBACK=%~dp0logs\pwm_fix_%RUN_ID%.bin"
if exist "%LOG%" goto choose_log
if exist "%READBACK%" goto choose_log
set "READBACK_POSIX=%READBACK:\=/%"
echo Target: STM32F103C8. Complete V2.3 PA12 PWMFIX firmware.
echo Keep the motors disconnected during programming and readback.
echo Checking the SWD connection...
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "read32 0xE000ED00" > "%LOG%" 2>&1
if errorlevel 1 goto connection_failed
findstr /i /c:"e000ed00:" "%LOG%" >nul
if errorlevel 1 goto connection_failed
echo Programming PWMFIX using sector erase; calibration pages are excluded...
"%PYOCD%" flash --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --erase sector --format hex "%FW%" >> "%LOG%" 2>&1
if errorlevel 1 goto flash_failed
echo Reading back the complete 18360-byte firmware image...
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "savemem 0x08000000 0x47B8 '%READBACK_POSIX%'" >> "%LOG%" 2>&1
if errorlevel 1 goto verify_failed
if not exist "%READBACK%" goto verify_failed
certutil.exe -hashfile "%READBACK%" SHA256 | findstr /i /x /c:"4a6bbbf2dc3b22096f3378e38cd339efb598a64bf14f8af3f480f60008a32a66" >nul
if errorlevel 1 goto verify_failed
type "%LOG%"
echo.
echo FLASH AND FULL IMAGE READBACK VERIFIED.
echo Power OFF, reconnect motors with the drive wheels raised, then power ON.
echo Select mode 3, hold the baseboard button for 1.2 seconds, and release.
echo After the 3-second preparation, the B motor runs for the configured test duration.
echo Default duration remains 0.5 seconds at 35 percent PWM.
echo Display 8 means the test ended; observe whether the motor actually turned.
set "RESULT=0"
goto finish
:connection_failed
type "%LOG%"
echo SWD check failed. Flash programming was not started.
goto finish
:flash_failed
type "%LOG%"
echo Flash command failed. Save this log.
goto finish
:verify_failed
type "%LOG%"
echo Readback verification failed. Keep motors disconnected and save this log.
goto finish
:wrong_firmware
echo Firmware SHA-256 does not match this PWMFIX build. Nothing was programmed.
goto done
:missing_file
echo Required PyOCD, STM32F1 pack, or PWMFIX HEX file is missing.
goto done
:finish
echo Log: "%LOG%"
:done
echo.
pause
exit /b %RESULT%
