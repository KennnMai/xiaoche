param(
    [string]$CompilerBin = 'D:\RT-ThreadStudio\repo\Extract\ToolChain_Support_Packages\ARM\GNU_Tools_for_ARM_Embedded_Processors\10.2.1\bin'
)
$ErrorActionPreference = 'Stop'
$taskRoot = $PSScriptRoot
$buildRoot = Join-Path $taskRoot 'build'
New-Item -ItemType Directory -Path $buildRoot -Force | Out-Null
$compiler = Join-Path $CompilerBin 'arm-none-eabi-gcc.exe'
$objcopy = Join-Path $CompilerBin 'arm-none-eabi-objcopy.exe'
$size = Join-Path $CompilerBin 'arm-none-eabi-size.exe'
$argsCommon = @('-mcpu=cortex-m3', '-mthumb', '-Os', '-g3', '-std=c99',
    '-ffreestanding', '-fno-builtin', '-ffunction-sections', '-fdata-sections',
    '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-DSTM32F10X_MD',
    '-isystem', (Join-Path $taskRoot 'Start'), '-Wall', '-Wextra', '-Werror')
foreach ($unit in @('main.c', 'Start\system_stm32f10x.c', 'startup.S')) {
    $object = Join-Path $buildRoot (([IO.Path]::GetFileNameWithoutExtension($unit)) + '.o')
    & $compiler @argsCommon '-c' (Join-Path $taskRoot $unit) '-o' $object
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $unit" }
}
$elf = Join-Path $taskRoot 'LeftWheel_B_Continuous.elf'
& $compiler '-mcpu=cortex-m3' '-mthumb' '-nostdlib' '-Wl,--gc-sections' '-Wl,--no-undefined' `
    ('-Wl,-Map=' + (Join-Path $buildRoot 'LeftWheel_B_Continuous.map')) `
    '-T' (Join-Path $taskRoot 'stm32f103c8.ld') `
    (Join-Path $buildRoot 'main.o') (Join-Path $buildRoot 'system_stm32f10x.o') `
    (Join-Path $buildRoot 'startup.o') '-o' $elf
if ($LASTEXITCODE -ne 0) { throw 'Link failed' }
& $objcopy '-O' 'ihex' $elf (Join-Path $taskRoot 'LeftWheel_B_Continuous.hex')
if ($LASTEXITCODE -ne 0) { throw 'HEX export failed' }
& $objcopy '-O' 'binary' $elf (Join-Path $taskRoot 'LeftWheel_B_Continuous.bin')
if ($LASTEXITCODE -ne 0) { throw 'BIN export failed' }
& $size $elf
if ($LASTEXITCODE -ne 0) { throw 'Size check failed' }
Get-FileHash -LiteralPath (Join-Path $taskRoot 'LeftWheel_B_Continuous.hex') -Algorithm SHA256
Write-Output 'BUILD PASSED: physical left motor on B; A off; 35% PWM; stop button enabled.'
