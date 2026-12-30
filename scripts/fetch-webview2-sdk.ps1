<#
.SYNOPSIS
    Download the official Microsoft.Web.WebView2 NuGet SDK (x64) into sdk/windows.

.DESCRIPTION
    The WebView2 Runtime is built into Windows 10/11, but the application still
    needs the WebView2 SDK headers and loader library to compile and launch it.
    SDK binaries are not committed to this repository; run this script before
    building project.windows.yml.

    Set WEBVIEW2_VERSION to pin a specific NuGet version, otherwise the latest
    stable version is fetched from the official NuGet flat-container API.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts\fetch-webview2-sdk.ps1
#>
param([string]$ProjectRoot = (Get-Location).Path)
$ErrorActionPreference = 'Stop'

$dst = Join-Path $projectRoot 'sdk\windows'
$tmp = Join-Path $env:TEMP 'typephp-webview2-sdk'
New-Item -ItemType Directory -Force -Path $dst, $tmp | Out-Null

$version = $env:WEBVIEW2_VERSION
if ([string]::IsNullOrWhiteSpace($version)) {
    $index = Invoke-RestMethod -Uri 'https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/index.json'
    $stable = @($index.versions | Where-Object { $_ -notmatch '-' })
    if ($stable.Count -eq 0) { throw 'No stable Microsoft.Web.WebView2 version found on NuGet' }
    $version = $stable[-1]
}

Write-Output "WebView2 SDK version: $version"
$pkg = Join-Path $tmp "microsoft.web.webview2.$version.nupkg"
$uri = "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg"
Invoke-WebRequest -Uri $uri -OutFile $pkg

# Expand-Archive requires a .zip extension, so copy the .nupkg before extracting.
$zip = Join-Path $tmp "microsoft.web.webview2.$version.zip"
Copy-Item -LiteralPath $pkg -Destination $zip -Force
$unpacked = Join-Path $tmp "unpacked-$version"
Expand-Archive -Path $zip -DestinationPath $unpacked -Force

$header = Join-Path $unpacked 'build\native\include\WebView2.h'
$native = Join-Path $unpacked 'build\native\x64'
foreach ($file in @('WebView2.h', 'WebView2Loader.dll.lib', 'WebView2Loader.dll', 'WebView2LoaderStatic.lib')) {
    $src = if ($file -eq 'WebView2.h') { $header } else { Join-Path $native $file }
    if (-not (Test-Path -LiteralPath $src)) {
        throw "Missing $file in Microsoft.Web.WebView2 $version package ($src)"
    }
    Copy-Item -LiteralPath $src -Destination (Join-Path $dst $file) -Force
    Write-Output "Installed: $dst\$file"
}
Write-Output "Done. SDK files are in $dst (ignored by git)."
