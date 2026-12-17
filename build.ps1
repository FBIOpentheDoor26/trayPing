param(
    [ValidateSet('auto', 'msvc', 'zig', 'mingw')]
    [string]$Compiler = 'auto',
    [string]$ZigPath = 'zig'
)

$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    if ($Compiler -eq 'auto') {
        if (Get-Command cl.exe -ErrorAction SilentlyContinue) { $Compiler = 'msvc' }
        elseif (Get-Command $ZigPath -ErrorAction SilentlyContinue) { $Compiler = 'zig' }
        elseif (Get-Command gcc.exe -ErrorAction SilentlyContinue) { $Compiler = 'mingw' }
        else { throw 'Use a Visual Studio Developer PowerShell, Zig, or MinGW-w64.' }
    }
    New-Item -ItemType Directory -Force build | Out-Null
    $sources = @('trayping.c', 'probe.c')
    $resource = 'build/trayping.res'
    $libraries = @('user32', 'gdi32', 'shell32', 'advapi32', 'ws2_32', 'iphlpapi', 'winhttp', 'comdlg32', 'dwmapi', 'comctl32')
    if ($Compiler -eq 'msvc') {
        $linkLibraries = $libraries | ForEach-Object { "$_.lib" }
        & rc.exe /nologo /fo $resource trayping.rc
        if ($LASTEXITCODE -ne 0) { throw "Resource compiler exited with code $LASTEXITCODE." }
        & cl.exe /nologo /TC /std:c17 /utf-8 /W4 /O2 /MT /D_WIN32_WINNT=0x0A00 /Fo'build\' /Fe'build\TrayPing.exe' @sources $resource /link /MANIFEST:NO /SUBSYSTEM:WINDOWS @linkLibraries
    } else {
        $linkLibraries = $libraries | ForEach-Object { "-l$_" }
        $options = @('-std=c17', '-O2', '-Wall', '-Wextra', '-municode')
        if ($Compiler -eq 'zig') {
            $env:ZIG_GLOBAL_CACHE_DIR = Join-Path $PWD 'build\zig-global-cache'
            $env:ZIG_LOCAL_CACHE_DIR = Join-Path $PWD 'build\zig-cache'
            & $ZigPath rc /fo $resource trayping.rc
            if ($LASTEXITCODE -ne 0) { throw "Resource compiler exited with code $LASTEXITCODE." }
            & $ZigPath cc -target x86_64-windows-gnu @options @sources $resource @linkLibraries '-Wl,--subsystem,windows' -o build/TrayPing.exe
        } else {
            & windres.exe -O coff trayping.rc build/trayping-resource.o
            if ($LASTEXITCODE -ne 0) { throw "Resource compiler exited with code $LASTEXITCODE." }
            & gcc.exe -D_WIN32_WINNT=0x0A00 @options -mwindows @sources build/trayping-resource.o @linkLibraries -o build/TrayPing.exe
        }
    }
    if ($LASTEXITCODE -ne 0) { throw "C compiler exited with code $LASTEXITCODE." }
    Get-Item build/TrayPing.exe
} finally {
    Pop-Location
}
