# Build (and flash) the imu_shaker firmware for the Seeed XIAO ESP32-S3.
#
#   .\build.ps1                 # build into .\build
#   .\build.ps1 -Flash COM23    # build, then flash over the board's USB port
#   .\build.ps1 -Clean          # a build from nothing
#
# Run it from native PowerShell: under Git Bash / MSYS idf.py builds nothing
# while still exiting 0. ESP-IDF 6.1 is the version the WiCAN firmware builds
# with; the three paths are the Espressif installer's own and can be given.
param(
    [string]$Flash = '',
    [switch]$Clean,
    [string]$IdfPath = 'C:\esp\v6.1\esp-idf',
    [string]$IdfTools = 'C:\Espressif',
    [string]$IdfVenv = 'C:\Espressif\tools\python\v6.1\venv'
)

$ErrorActionPreference = 'Stop'

if ($env:MSYSTEM) {
    Write-Error "Run this from native PowerShell, not Git Bash/MSYS (MSYSTEM=$env:MSYSTEM)."
}
if (-not (Test-Path "$IdfPath\tools\idf.py")) {
    Write-Error "no ESP-IDF at $IdfPath (give -IdfPath, -IdfTools and -IdfVenv)"
}

$env:IDF_PATH                     = $IdfPath
$env:IDF_TOOLS_PATH               = $IdfTools
$env:IDF_PYTHON_ENV_PATH          = $IdfVenv
$env:IDF_PYTHON_CHECK_CONSTRAINTS = 'no'
$env:ESP_IDF_VERSION              = '6.1'
$env:ESP_ROM_ELF_DIR              = "$IdfTools\tools\esp-rom-elfs\20241011\"
$env:PATH = "$IdfVenv\Scripts;" +
            "$IdfTools\tools\ninja\1.12.1;$IdfTools\tools\cmake\4.0.3\bin;" +
            "$IdfTools\tools\xtensa-esp-elf\esp-15.2.0_20251204\xtensa-esp-elf\bin;" +
            "$IdfTools\tools\ccache\4.12.1\ccache-4.12.1-windows-x86_64;" +
            "$IdfTools\tools\idf-git\2.34.2\cmd;" + $env:PATH

Push-Location $PSScriptRoot
try {
    if ($Clean) {
        python "$env:IDF_PATH\tools\idf.py" fullclean
    }

    python "$env:IDF_PATH\tools\idf.py" build
    if ($LASTEXITCODE -ne 0) { Write-Error "build failed (exit $LASTEXITCODE)" }

    $bin = Join-Path $PSScriptRoot 'build\imu_shaker.bin'
    if (-not (Test-Path $bin)) { Write-Error "no $bin after the build" }
    $built = Get-Item $bin
    Write-Host ("OK: {0} ({1} bytes, {2})" -f $bin, $built.Length, $built.LastWriteTime)

    if ($Flash) {
        python "$env:IDF_PATH\tools\idf.py" -p $Flash flash
        if ($LASTEXITCODE -ne 0) { Write-Error "flash failed (exit $LASTEXITCODE)" }
        Write-Host "OK: flashed over $Flash"
    }
}
finally {
    Pop-Location
}
