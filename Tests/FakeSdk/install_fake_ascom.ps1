# Registers Tests/FakeSdk/FakeAscomCamera.cs as an ASCOM camera driver of this computer (CI; needs an administrator)
$ErrorActionPreference = "Stop"
$net = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319"
$out = Join-Path ([System.IO.Path]::GetTempPath()) "FakeAscomCamera.dll"
& "$net\csc.exe" /nologo /target:library /platform:anycpu "/out:$out" (Join-Path $PSScriptRoot "FakeAscomCamera.cs")
if ($LASTEXITCODE -ne 0) { throw "csc" }
& "$net\RegAsm.exe" /nologo /codebase $out
if ($LASTEXITCODE -ne 0) { throw "RegAsm" }
$key = "HKLM:\SOFTWARE\WOW6432Node\ASCOM\Camera Drivers\AstroFake.Camera"
New-Item -Path $key -Force -Value "Fake ASCOM Camera" | Out-Null
exit 0
