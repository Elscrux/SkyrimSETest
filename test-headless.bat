@echo off
setlocal
rem Test the headless CK re-save: deploy the Debug DLL, run CK with
rem -ResavePlugin:BSAssets.esm, and verify the plugin was rewritten.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Test-HeadlessResave.ps1" %*
exit /b %ERRORLEVEL%
