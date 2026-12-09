# Read-only diagnostic. The board should already be stopped on display 9.
# Attach preserves RAM; there are no reset, erase, flash, or memory-write commands.
param([string]$RamDump)
$ErrorActionPreference = 'Stop'
if ($RamDump) {
    $ramPath = (Resolve-Path -LiteralPath $RamDump).Path
} else {
    $sdkPath = 'D:\RT-ThreadStudio\repo\Extract\Debugger_Support_Packages\RealThread\PyOCD\0.1.3'
    $probeTool = Join-Path $sdkPath 'pyocd.exe'
    $devicePack = Join-Path $sdkPath 'packs\Keil.STM32F1xx_DFP.2.3.0-small.pack'
    if (!(Test-Path -LiteralPath $probeTool) -or !(Test-Path -LiteralPath $devicePack)) {
        throw 'Existing PyOCD executable or STM32F1 device pack is missing.'
    }
    $logRoot = Join-Path $PSScriptRoot 'logs'
    New-Item -ItemType Directory -Path $logRoot -Force | Out-Null
    $runTag = 'fault_' + (Get-Date -Format 'yyyyMMdd_HHmmss') + '_' + [guid]::NewGuid().ToString('N').Substring(0,8)
    $ramPath = Join-Path $logRoot ($runTag + '.bin')
    $logPath = Join-Path $logRoot ($runTag + '.log')
    $memoryCommand = "savemem 0x20000000 0x5000 '" + $ramPath.Replace('\','/') + "'"
    Write-Output 'Keep the board stopped on display 9. Do not reset it before this read.'
    Write-Output 'Read-only SWD attach: no reset, Flash erase, or programming.'
    & $probeTool commander --no-config --pack $devicePack --target stm32f103c8 `
        --frequency 100000 --no-wait --connect attach --command $memoryCommand *> $logPath
    $probeExit = $LASTEXITCODE
    Get-Content -LiteralPath $logPath
    if ($probeExit -ne 0 -or !(Test-Path -LiteralPath $ramPath)) {
        throw "Could not read RAM. Connect DAPLink USB, GND, SWCLK and SWDIO; keep target powered. Log: $logPath"
    }
}
$ramBytes = [IO.File]::ReadAllBytes($ramPath)
if ($ramBytes.Length -ne 0x5000) { throw 'RAM dump is incomplete; expected 20480 bytes.' }
$ramText = [Text.Encoding]::ASCII.GetString($ramBytes)
$messages = @([regex]::Matches($ramText, 'ERR [\x20-\x7e]{1,200}') |
    ForEach-Object { $_.Value } | Sort-Object -Unique)
if ($messages.Count -eq 0) {
    Write-Output 'No ERR text found. Reproduce display 9, leave power on, then run this again.'
} else {
    Write-Output 'Error strings retained in RAM (may include an earlier message):'
    $messages | ForEach-Object { Write-Output $_ }
}
Write-Output ('Saved RAM: ' + $ramPath)
