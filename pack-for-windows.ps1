param(
    [string]$BuildDir = "",
    [string]$Config = "Release",
    [string]$OutputDir = "dist",
    [string]$Version = $env:VERSION,
    [string]$VecguiVulkan = $(if ($env:VECGUI_VULKAN) { $env:VECGUI_VULKAN } else { "OFF" }),
    [switch]$PackOnly
)

$ErrorActionPreference = "Stop"

$RootDir = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = if ($PackOnly) { "cmake-build-release" } else { "build" }
}
$ResolvedBuildDir = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RootDir $BuildDir }
$ResolvedOutputDir = if ([System.IO.Path]::IsPathRooted($OutputDir)) { $OutputDir } else { Join-Path $RootDir $OutputDir }

if (-not $PackOnly) {
    if ([string]::IsNullOrWhiteSpace($env:VCPKG_ROOT)) {
        if (-not [string]::IsNullOrWhiteSpace($env:VCPKG_INSTALLATION_ROOT)) {
            $env:VCPKG_ROOT = $env:VCPKG_INSTALLATION_ROOT
        } else {
            Write-Error "VCPKG_ROOT is not set. Please set VCPKG_ROOT to your vcpkg installation directory."
            exit 1
        }
    }

    Write-Host "[Aviateur] Building Windows $Config in: $ResolvedBuildDir"
    Write-Host "[Aviateur] Using VCPKG_ROOT: $env:VCPKG_ROOT"

    cmake -S $RootDir -B $ResolvedBuildDir `
        -DCMAKE_BUILD_TYPE=$Config `
        -DVECGUI_VULKAN=$VecguiVulkan
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    cmake --build $ResolvedBuildDir --config $Config --parallel
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
}

# Locate aviateur.exe (supports both multi-config generators like VS and single-config like Ninja)
$CandidateDirs = @(
    (Join-Path $ResolvedBuildDir "bin\$Config"),
    (Join-Path $ResolvedBuildDir "bin")
)

$BinDir = $null
foreach ($dir in $CandidateDirs) {
    if (Test-Path -Path (Join-Path $dir "aviateur.exe") -PathType Leaf) {
        $BinDir = $dir
        break
    }
}

if (-not $BinDir) {
    Write-Error "aviateur.exe not found in: $($CandidateDirs -join ', ')"
    exit 1
}

$ExePath = Join-Path $BinDir "aviateur.exe"
$AssetsDir = Join-Path $BinDir "assets"
if (-not (Test-Path -Path $AssetsDir -PathType Container)) {
    Write-Error "assets directory not found at: $AssetsDir"
    exit 1
}

# Download rcedit-x64.exe if needed
Write-Host "[Aviateur] Setting icon on $ExePath..."
$RceditName = "rcedit-x64.exe"
$RceditUrl = "https://github.com/electron/rcedit/releases/download/v2.0.0/$RceditName"
$RceditPath = Join-Path $RootDir $RceditName
if (-not (Test-Path -Path $RceditPath -PathType Leaf)) {
    $RceditPath = Join-Path $ResolvedBuildDir $RceditName
}

if (-not (Test-Path -Path $RceditPath -PathType Leaf)) {
    Write-Host "Downloading $RceditName from $RceditUrl ..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri $RceditUrl -OutFile $RceditPath -UseBasicParsing -ErrorAction Stop
}

$IconPath = Join-Path $RootDir "assets\logo.ico"
& $RceditPath $ExePath --set-icon $IconPath
if ($LASTEXITCODE -ne 0) {
    Write-Error "rcedit failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}
Write-Host "[Aviateur] Set icon successfully!"

# Stage clean release files and create zip
$StageDir = Join-Path $ResolvedBuildDir "package-stage"
if (Test-Path -Path $StageDir) {
    Remove-Item -Path $StageDir -Recurse -Force
}
New-Item -Path $StageDir -ItemType Directory | Out-Null

Copy-Item -Path $ExePath -Destination $StageDir
Get-ChildItem -Path $BinDir -Filter "*.dll" -File | Copy-Item -Destination $StageDir
Copy-Item -Path $AssetsDir -Destination (Join-Path $StageDir "assets") -Recurse

New-Item -Path $ResolvedOutputDir -ItemType Directory -Force | Out-Null
$ZipName = if ([string]::IsNullOrWhiteSpace($Version)) {
    "Aviateur-windows-x86_64.zip"
} else {
    "Aviateur-$Version-windows-x86_64.zip"
}
$ZipPath = Join-Path $ResolvedOutputDir $ZipName

if (Test-Path -Path $ZipPath) {
    Remove-Item -Path $ZipPath -Force
}

Write-Host "[Aviateur] Creating zip archive: $ZipPath"
Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -Force
Remove-Item -Path $StageDir -Recurse -Force

Write-Host "[Aviateur] Windows package created at: $ZipPath"
