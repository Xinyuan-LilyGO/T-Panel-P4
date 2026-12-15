[CmdletBinding()]
param(
    [string]$Example,

    [ValidateSet('standard', 'rect', 'round')]
    [string]$HardwareVersion = 'standard',

    [ValidateSet('build', 'flash', 'monitor', 'flash-monitor', 'menuconfig', 'reconfigure', 'fullclean', 'list')]
    [string]$Action = 'build',

    [string]$Port = ''
)

$ErrorActionPreference = 'Stop'
$available = @(& cmake -P (Join-Path $PSScriptRoot 'cmake/t_panel_p4_examples.cmake'))
if ($LASTEXITCODE -ne 0 -or -not $available.Count) {
    throw 'Cannot discover firmware examples under main/examples.'
}
if ($Action -eq 'list') {
    $available
    return
}

$HardwareVersion = $HardwareVersion.ToLowerInvariant()
if (-not $PSBoundParameters.ContainsKey('Example')) {
    $profiles = Join-Path $PSScriptRoot 'components/bsp/t_panel_p4/profiles/profiles.cmake'
    $Example = & cmake "-DT_PANEL_P4_HARDWARE_VERSION=$HardwareVersion" -P $profiles
    if ($LASTEXITCODE -ne 0 -or -not $Example) {
        throw "Cannot resolve the default example for '$HardwareVersion'."
    }
}
$Example = $Example.ToLowerInvariant().Replace('\', '/')
if ($Example -cnotmatch '^[a-z0-9][a-z0-9_-]*(/[a-z0-9][a-z0-9_-]*)*\z') {
    throw "Invalid example path '$Example'. Use a directory below main/examples."
}
if ($Example -cnotin $available) {
    throw "Unknown example '$Example'. Available examples: $($available -join ', ')"
}

$buildDirectory = Join-Path $PSScriptRoot "build/$HardwareVersion-$($Example.Replace('/', '-'))"
# The shared BSP declares its managed dependencies per hardware profile. Keep
# the component manager enabled on reconfigure so it can apply those rules.
$env:IDF_COMPONENT_MANAGER = '1'

if (-not $env:IDF_PATH) {
    throw 'IDF_PATH is not set. Run this script from an exported ESP-IDF shell.'
}
$idfScript = Join-Path $env:IDF_PATH 'tools/idf.py'
if (-not (Test-Path -LiteralPath $idfScript -PathType Leaf)) {
    throw "idf.py was not found at '$idfScript'."
}

$pythonExecutable = $null
$pythonCandidates = @()
if ($env:IDF_PYTHON_ENV_PATH) {
    $pythonCandidates += Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts/python.exe'
}
if ($env:IDF_TOOLS_PATH) {
    $pythonCandidates += Get-ChildItem -LiteralPath (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName 'Scripts/python.exe' }
}
$pythonCommand = Get-Command python -ErrorAction SilentlyContinue
if ($null -ne $pythonCommand) {
    $pythonCandidates += $pythonCommand.Source
}
foreach ($candidate in ($pythonCandidates | Select-Object -Unique)) {
    if (Test-Path -LiteralPath $candidate -PathType Leaf) {
        & $candidate -c 'import esp_idf_monitor' 2>$null
        if ($LASTEXITCODE -eq 0) {
            $pythonExecutable = $candidate
            break
        }
    }
}
if (-not $pythonExecutable) {
    throw 'An ESP-IDF Python environment was not found. Run export.ps1 from an ESP-IDF terminal.'
}
$env:IDF_PYTHON_ENV_PATH = Split-Path (Split-Path $pythonExecutable -Parent) -Parent

$idfArguments = @(
    '-B', $buildDirectory,
    '-D', "T_PANEL_P4_HARDWARE_VERSION=$HardwareVersion",
    '-D', "T_PANEL_P4_EXAMPLE=$Example"
)
$ninjaCommand = Get-Command ninja -ErrorAction SilentlyContinue
if ($null -ne $ninjaCommand) {
    $idfArguments += @('-D', "CMAKE_MAKE_PROGRAM=$($ninjaCommand.Source)")
}
if ($Port) {
    $idfArguments += @('-p', $Port)
}

if ($Action -eq 'flash-monitor') {
    $idfArguments += @('flash', 'monitor')
} else {
    $idfArguments += $Action
}

Write-Host "Hardware:  $HardwareVersion"
Write-Host "Example:   $Example"
Write-Host "Build dir: $buildDirectory"

Push-Location $PSScriptRoot
try {
    & $pythonExecutable $idfScript @idfArguments
    if ($LASTEXITCODE -ne 0) {
        throw "idf.py failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}

