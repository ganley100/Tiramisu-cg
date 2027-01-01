# Packages out\desktop\ChrisGameLibrary.exe (from tools\build-windows.cmd) as
# the MSIX that can be the full screen experience home app, signs it with a
# certificate made on this PC (kept in out\desktop\local.pfx and reused), and
# installs it. Run from the cloned folder:
#   powershell -ExecutionPolicy Bypass -File tools\install-windows.ps1
# It asks for administrator rights once, to trust the certificate.
param([switch]$NoInstall)
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")

if (-not (Test-Path out\desktop\ChrisGameLibrary.exe)) {
  Write-Host "Build it first: tools\build-windows.cmd"; exit 1
}
$L = "out\desktop\layout"
Remove-Item -Recurse -Force $L -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$L\Assets", "$L\Public" | Out-Null
Copy-Item out\desktop\ChrisGameLibrary.exe $L
Copy-Item package\desktop\CustomCapability.SCCD $L
$ver = if ($env:DESKTOP_VERSION) { $env:DESKTOP_VERSION } else { "0.3.11.0" }
(Get-Content package\desktop\AppxManifest.xml -Raw) -replace 'Version="0\.3\.0\.0"', "Version=`"$ver`"" |
  Set-Content -Encoding UTF8 "$L\AppxManifest.xml"
Copy-Item package\desktop\Public.txt "$L\Public\readme.txt"
Add-Type -AssemblyName System.Drawing
foreach ($a in @(@("StoreLogo.png",50), @("Square150x150Logo.png",150), @("Square44x44Logo.png",44), @("SplashScreen.png",620))) {
  $logo = "package\branding\logo.png"
  $bmp = New-Object System.Drawing.Bitmap $a[1], $a[1]
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.Clear([System.Drawing.Color]::FromArgb(255, 16, 18, 24))
  if (Test-Path $logo) {
    $img = [System.Drawing.Image]::FromFile((Resolve-Path $logo).Path)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $m = [int]($a[1] * 0.1); $g.DrawImage($img, $m, $m, $a[1] - 2 * $m, $a[1] - 2 * $m); $img.Dispose()
  }
  $g.Dispose()
  $bmp.Save("$L\Assets\$($a[0])")
}
$sdk = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\makeappx.exe" -ErrorAction SilentlyContinue |
  Sort-Object FullName | Select-Object -Last 1
if (-not $sdk) { Write-Host "The Windows SDK is missing: add it in the Visual Studio Installer."; exit 1 }
$bin = Split-Path $sdk.FullName
$msix = "out\desktop\ChrisGameLibrary.msix"
& "$bin\makeappx.exe" pack /o /d $L /p $msix | Out-Null
if ($LASTEXITCODE -ne 0) { Write-Host "makeappx failed"; exit 1 }

# this PC's own signing certificate, publisher as in the manifest
$pfx = "out\desktop\local.pfx"; $cer = "out\desktop\local.cer"
$pass = ConvertTo-SecureString -String "local" -Force -AsPlainText
if (-not (Test-Path $pfx)) {
  $cert = New-SelfSignedCertificate -Type Custom -Subject "CN=TiramisuDev" -KeyUsage DigitalSignature `
    -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(10) `
    -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
  Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $pass | Out-Null
  Export-Certificate -Cert $cert -FilePath $cer | Out-Null
}
& "$bin\signtool.exe" sign /q /fd SHA256 /f $pfx /p local $msix
if ($LASTEXITCODE -ne 0) { Write-Host "signing failed"; exit 1 }
Write-Host "Packaged $msix"
if ($NoInstall) { exit 0 }

# trust the certificate (administrator) and turn on Developer Mode, once
$cerFull = (Resolve-Path $cer).Path
$rule = Get-NetFirewallRule -DisplayName "Chris Game Library web portal" -ErrorAction SilentlyContinue
$trusted = Get-ChildItem Cert:\LocalMachine\TrustedPeople |
  Where-Object { $_.Thumbprint -eq (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $cerFull).Thumbprint }
if (-not $trusted -or -not $rule) {
  Start-Process powershell -Verb RunAs -Wait -ArgumentList @("-NoProfile", "-Command",
    "Import-Certificate -FilePath '$cerFull' -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null; " +
    "reg add HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock /t REG_DWORD /f /v AllowDevelopmentWithoutDevLicense /d 1 | Out-Null; " +
    "if (-not (Get-NetFirewallRule -DisplayName 'Chris Game Library web portal' -ErrorAction SilentlyContinue)) { " +
    "New-NetFirewallRule -DisplayName 'Chris Game Library web portal' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 9127 -Profile Private | Out-Null }")
}
Get-AppxPackage Chris.GameLibraryWindows | Remove-AppxPackage -ErrorAction SilentlyContinue
Add-AppxPackage -Path $msix
Write-Host ""
Write-Host "Installed. To boot into it: Settings > Gaming > Full screen experience > Choose home app > Chris Game Library"
