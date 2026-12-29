@echo off
rem Chris Game Library for Windows - install (run as administrator).
rem 1) Developer Mode must be on: Settings > System > Advanced > Developer Mode.
rem 2) Trusts the app's own signing certificate (dev.cer) for app installs only,
rem    then installs ChrisGameLibrary.msix.
rem 3) Then: Settings > Gaming > Full screen experience > Choose home app >
rem    Chris Game Library.
cd /d "%~dp0"
certutil -addstore TrustedPeople dev.cer || goto fail
rem the web portal (phones and PCs on your home Wi-Fi reach port 9127)
netsh advfirewall firewall delete rule name="Chris Game Library web portal" >nul 2>nul
netsh advfirewall firewall add rule name="Chris Game Library web portal" dir=in action=allow protocol=TCP localport=9127 profile=private >nul
powershell -NoProfile -Command "Add-AppxPackage -Path '.\ChrisGameLibrary.msix' -ForceUpdateFromAnyVersion" || goto fail
echo.
echo Installed. Now open Settings ^> Gaming ^> Full screen experience and choose
echo Chris Game Library as the home app.
pause
exit /b 0
:fail
echo.
echo Install failed. Is Developer Mode on, and did you run this as administrator?
pause
exit /b 1
