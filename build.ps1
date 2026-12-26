param(
    [string]$Compiler,
    [switch]$Test,
    [switch]$Devices
)
$ErrorActionPreference = 'Stop'
if (-not $Compiler) {
    $Compiler = Join-Path $env:LOCALAPPDATA 'EnergyBuild\zig-x86_64-windows-0.14.1\zig.exe'
    if (-not (Test-Path -LiteralPath $Compiler -PathType Leaf)) {
        $Compiler = (Get-Command zig.exe -CommandType Application -ErrorAction Stop).Source
    }
}
$Compiler = (Resolve-Path -LiteralPath $Compiler).Path
function Invoke-EnergyCompiler {
    & $Compiler @args
    if ($LASTEXITCODE -ne 0) { throw "Compiler failed with exit code $LASTEXITCODE." }
}
Push-Location -LiteralPath $PSScriptRoot
try {
    [void][IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot 'build'))
    $common = @('-std=c++17','-Os','-Wall','-Wextra','-Werror','-fno-rtti','-fno-exceptions','-DNOMINMAX','-s')
    $device = @('src/monitor.cpp','-lhid','-luser32','-lcfgmgr32')
    if ($Test -or $Devices) {
        Invoke-EnergyCompiler cc @common -DUNICODE -D_UNICODE tests/check.cpp src/panel.cpp @device -lgdi32 -ladvapi32 -o build/check.exe
        if ($Devices) { & .\build\check.exe --devices }
        else { & .\build\check.exe }
        if ($LASTEXITCODE -ne 0) {throw "Test failed with exit code $LASTEXITCODE."}
    }
    Invoke-EnergyCompiler rc /c 65001 /i assets /fo build/app.res assets/app.rc
    Invoke-EnergyCompiler cc @common -municode '-Wl,--subsystem,windows' src/main.cpp src/panel.cpp src/taskbar.cpp @device build/app.res -lgdi32 -lshell32 -ldwmapi -ladvapi32 -lcomctl32 -o build/Energy.exe
    Copy-Item -LiteralPath .\build\Energy.exe -Destination .\Energy.exe -Force
    Get-Item -LiteralPath .\Energy.exe | Select-Object FullName, Length
} finally {
    Pop-Location
}
