param(
    [string]$CompilerBin = 'D:\RT-ThreadStudio\repo\Extract\ToolChain_Support_Packages\ARM\GNU_Tools_for_ARM_Embedded_Processors\10.2.1\bin'
)
$ErrorActionPreference = 'Stop'
$fixRoot = $PSScriptRoot
$sourceRoot = Join-Path $fixRoot 'Source'
$buildRoot = Join-Path $fixRoot 'build'
New-Item -ItemType Directory -Path $buildRoot -Force | Out-Null
$compiler = Join-Path $CompilerBin 'arm-none-eabi-gcc.exe'
$objcopy = Join-Path $CompilerBin 'arm-none-eabi-objcopy.exe'
$size = Join-Path $CompilerBin 'arm-none-eabi-size.exe'
foreach ($tool in @($compiler,$objcopy,$size)) {
    if (-not (Test-Path -LiteralPath $tool)) { throw "Missing build tool: $tool" }
}

# Derive all 59 vector entries and weak aliases from the original ST startup.
$keilStartup = [IO.File]::ReadAllText((Join-Path $sourceRoot 'Start\startup_stm32f10x_md.s'))
$vectorPart = $keilStartup.Substring($keilStartup.IndexOf('__Vectors       DCD'))
$vectorPart = $vectorPart.Substring(0,$vectorPart.IndexOf('__Vectors_End'))
$vectors = @([regex]::Matches($vectorPart,'\bDCD\s+(\w+)') | ForEach-Object { $_.Groups[1].Value })
if ($vectors.Count -ne 59) { throw "Unexpected vector count: $($vectors.Count)" }
$vectors[0] = '_estack'
$asm = [Collections.Generic.List[string]]::new()
$asm.AddRange([string[]]@('.syntax unified','.cpu cortex-m3','.thumb',
    '.section .isr_vector,"a",%progbits','.balign 512','.global __Vectors','__Vectors:'))
foreach ($vector in $vectors) { $asm.Add("    .word $vector") }
$asm.AddRange([string[]]@(
    '.section .text.Reset_Handler,"ax",%progbits','.global Reset_Handler',
    '.type Reset_Handler,%function','.thumb_func','Reset_Handler:',
    '    ldr r0, =_sidata','    ldr r1, =_sdata','    ldr r2, =_edata',
    '1:  cmp r1, r2','    bcs 2f','    ldr r3, [r0], #4','    str r3, [r1], #4','    b 1b',
    '2:  ldr r1, =_sbss','    ldr r2, =_ebss','    movs r3, #0',
    '3:  cmp r1, r2','    bcs 4f','    str r3, [r1], #4','    b 3b',
    '4:  bl SystemInit','    bl main','    b Default_Handler',
    '.size Reset_Handler, .-Reset_Handler',
    '.section .text.Default_Handler,"ax",%progbits','.global Default_Handler',
    '.type Default_Handler,%function','.thumb_func','Default_Handler:','    b .'))
foreach ($vector in $vectors | Select-Object -Unique) {
    if ($vector -notin @('0','_estack','Reset_Handler')) {
        $asm.Add(".weak $vector")
        $asm.Add(".thumb_set $vector, Default_Handler")
    }
}
$asm.Add('.section .note.GNU-stack,"",%progbits')
$generatedStartup = Join-Path $buildRoot 'startup_stm32f10x_md_gcc.S'
[IO.File]::WriteAllText($generatedStartup,($asm -join "`n") + "`n",[Text.UTF8Encoding]::new($false))

$common = @('-mcpu=cortex-m3','-mthumb','-Os','-g3','-std=c99',
    '-ffunction-sections','-fdata-sections','-fno-unwind-tables','-fno-asynchronous-unwind-tables',
    '-DSTM32F10X_MD','--specs=nano.specs','-Wall','-Wextra','-Werror',
    '-isystem',(Join-Path $sourceRoot 'Start'),'-I',(Join-Path $sourceRoot 'App'),
    '-I',(Join-Path $sourceRoot 'ToF'),'-I',(Join-Path $sourceRoot 'ToF\modules'),
    '-I',(Join-Path $sourceRoot 'ToF\porting'))
$units = @('Start\system_stm32f10x.c','App\board.c','App\sensors.c','App\config.c',
    'App\control.c','App\main.c','ToF\modules\vl53l4cd_api.c','ToF\porting\platform.c')
$objects = [Collections.Generic.List[string]]::new()
foreach ($unit in $units) {
    $object = Join-Path $buildRoot (([IO.Path]::GetFileNameWithoutExtension($unit)) + '.o')
    & $compiler @common '-c' (Join-Path $sourceRoot $unit) '-o' $object
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $unit" }
    $objects.Add($object)
}
foreach ($unit in @((Join-Path $fixRoot 'GCC\compat.c'),$generatedStartup)) {
    $object = Join-Path $buildRoot (([IO.Path]::GetFileNameWithoutExtension($unit)) + '.o')
    & $compiler @common '-c' $unit '-o' $object
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $unit" }
    $objects.Add($object)
}
$elf = Join-Path $fixRoot 'Car_V23_PA12_PWMFix.elf'
& $compiler '-mcpu=cortex-m3' '-mthumb' '-nostartfiles' '--specs=nano.specs' '--specs=nosys.specs' `
    '-Wl,--gc-sections' '-Wl,--no-undefined' '-Wl,--fatal-warnings' `
    ('-Wl,-Map=' + (Join-Path $buildRoot 'Car_V23_PA12_PWMFix.map')) `
    '-T' (Join-Path $fixRoot 'GCC\stm32f103c8.ld') @objects '-o' $elf
if ($LASTEXITCODE -ne 0) { throw 'Link failed' }
foreach ($format in @(@('ihex','hex'),@('binary','bin'))) {
    & $objcopy '--gap-fill' '0xFF' '-O' $format[0] $elf (Join-Path $fixRoot ('Car_V23_PA12_PWMFix.' + $format[1]))
    if ($LASTEXITCODE -ne 0) { throw "Export failed: $($format[0])" }
}
& $size $elf
if ($LASTEXITCODE -ne 0) { throw 'Size check failed' }
Get-FileHash -LiteralPath (Join-Path $fixRoot 'Car_V23_PA12_PWMFix.hex') -Algorithm SHA256
Write-Output 'BUILD PASSED: complete V2.3 PA12 firmware with free-running TIM4 PWM.'
