# Run with PowerShell and CMake, without the ESP-IDF toolchain or a board.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$config = Join-Path $root 'cmake/t_panel_p4_config.cmake'
$examples = @(& (Join-Path $root 'build.ps1') -Action list)

# Keep expectations independent of example.cmake so a lost restriction fails the test.
$defaults = [ordered]@{ standard = 'factory_standard'; round = 'factory_round'; rect = 'lcd_touch' }
$restricted = @{
    'factory_standard' = 'standard'
    'factory_round'    = 'round'
    'audio/aec'        = 'rect'
    'sensor/qmi8658c'  = 'rect'
    'sensor/qmc6309'   = 'rect'
    'motor'            = 'rect'
    'map_view'         = 'standard', 'round'
    'sdio_esp32c5'     = 'standard', 'round'
    'xl9555'           = 'standard', 'round'
    'lr2021'           = 'standard', 'round'
}

function Test-PanelConfig([string[]]$Options, [string]$Expected, [switch]$Reject) {
    # Windows PowerShell converts native stderr to error records, including expected failures.
    $ErrorActionPreference = 'Continue'
    $log = & cmake @Options -P $config 2>&1
    $status = $LASTEXITCODE
    if (($status -ne 0) -ne $Reject.IsPresent -or "$log" -cnotmatch $Expected) {
        throw "Unexpected result for $Options (exit $status, expected '$Expected')`n$log"
    }
}

foreach ($name in ($restricted.Keys + @('audio/play_wav', 'lcd_touch'))) {
    if ($name -cnotin $examples) { throw "Missing example: $name" }
}
if ($examples -match '(^|/)host_tests(/|$)') { throw 'Host tests found in firmware list' }

foreach ($board in $defaults.Keys) {
    $hardware = "-DT_PANEL_P4_HARDWARE_VERSION=$board"
    Test-PanelConfig @($hardware) "/examples/$($defaults[$board])$"
    $allowed = 0
    foreach ($example in $examples) {
        $options = @($hardware, "-DT_PANEL_P4_EXAMPLE=$example")
        if ($restricted.ContainsKey($example) -and $board -notin $restricted[$example]) {
            Test-PanelConfig $options "Example '$example' requires " -Reject
        } else {
            Test-PanelConfig $options "/examples/$example$"
            $allowed++
        }
    }
    Write-Output "$board - $allowed allowed, $($examples.Count - $allowed) rejected"
}

foreach ($path in 'factory_round/', 'lr2021/', 'sensor//qmi8658c', 'audio\\aec', '../camera', '/camera') {
    Test-PanelConfig @("-DT_PANEL_P4_EXAMPLE=$path") 'Invalid T_PANEL_P4_EXAMPLE' -Reject
}
Test-PanelConfig @('-DT_PANEL_P4_EXAMPLE=map_view/host_tests') 'Unknown example' -Reject
Test-PanelConfig @('-DT_PANEL_P4_BOARD=ROUND', '-DT_PANEL_P4_HARDWARE_VERSION=round') '/examples/factory_round$'
Test-PanelConfig @('-DT_PANEL_P4_BOARD=round', '-DT_PANEL_P4_HARDWARE_VERSION=rect') 'conflicts' -Reject
Test-PanelConfig @('-DT_PANEL_P4_BOARD=RECT', '-DT_PANEL_P4_EXAMPLE=AUDIO\AEC') '/examples/audio/aec$'
Write-Output "PASS - $($examples.Count * $defaults.Count) combinations, defaults, paths and aliases"
