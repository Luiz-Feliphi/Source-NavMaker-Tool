<#
.SYNOPSIS
  Builds NavMaker for use on any 64-bit Windows PC: out\NavMaker (folder) and out\NavMaker-<version>-win-x64.zip.
#>
param([string]$Version = "0.1.0")

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$out = Join-Path $PSScriptRoot "out\NavMaker"
$bash = "$env:ProgramFiles\Git\bin\bash.exe"

& $bash ./build.sh build/main --target navmaker
if ($LASTEXITCODE -ne 0) { throw "The core did not build." }
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
dotnet publish Interface/NavMaker.App/NavMaker.App.csproj -c Release -r win-x64 --self-contained true `
    -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:DebugType=none -p:Version=$Version -o $out --nologo
if ($LASTEXITCODE -ne 0) { throw "The interface did not build." }
Copy-Item build/main/navmaker.exe $out
$zip = Join-Path $PSScriptRoot "out\NavMaker-$Version-win-x64.zip"
Compress-Archive -Path $out -DestinationPath $zip -Force
Write-Host "Built: $out\NavMakerApp.exe and $zip"
