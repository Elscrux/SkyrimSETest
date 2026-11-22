@echo off
setlocal
rem Build the Debug configuration (x64\Debug\SSE_winhttp.dll).
rem Rename the output to winhttp.dll when copying it next to CreationKit.exe.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Build-WinHttp.ps1" -Configuration Debug %*
set "exitCode=%ERRORLEVEL%"
if not "%exitCode%"=="0" (
    echo.
    echo Build failed with exit code %exitCode%.
)
exit /b %exitCode%
