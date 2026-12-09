@echo off
setlocal
cd /d "%~dp0"
set "SDK=D:\RT-ThreadStudio\repo\Extract\Debugger_Support_Packages\RealThread\PyOCD\0.1.3"
set "PYOCD=%SDK%\pyocd.exe"
set "PACK=%SDK%\packs\Keil.STM32F1xx_DFP.2.3.0-small.pack"
set "RESULT=1"
if not exist "%PYOCD%" goto missing_tool
if not exist "%PACK%" goto missing_tool
if not exist "%~dp0logs\" mkdir "%~dp0logs"
:choose_log
set "LOG=%~dp0logs\check_%RANDOM%_%RANDOM%.log"
if exist "%LOG%" goto choose_log
echo Checking DAPLink and STM32F103C8. No Flash erase or programming.
echo Keep the motors disconnected. The target must have a verified power supply.
echo This may take several seconds.
"%PYOCD%" list --probes --no-config > "%LOG%" 2>&1
if errorlevel 1 goto failed
"%PYOCD%" commander --no-config --pack "%PACK%" --target stm32f103c8 --frequency 100000 --no-wait --connect attach --command "read32 0xE000ED00" >> "%LOG%" 2>&1
if errorlevel 1 goto failed
findstr /i /c:"e000ed00:" "%LOG%" >nul
if errorlevel 1 goto failed
type "%LOG%"
echo.
echo CONNECTION CHECK PASSED: CPUID was read. No Flash was erased or programmed.
set "RESULT=0"
goto finish
:failed
type "%LOG%"
echo.
echo CONNECTION CHECK NOT PASSED. Do not flash yet. Share this output for diagnosis.
goto finish
:missing_tool
echo Required RT-Thread Studio PyOCD tool or STM32F1 pack was not found:
echo "%PYOCD%"
echo "%PACK%"
goto done
:finish
echo Log: "%LOG%"
:done
echo.
pause
exit /b %RESULT%
