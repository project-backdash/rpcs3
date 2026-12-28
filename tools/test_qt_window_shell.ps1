param([string]$Compiler = 'cl.exe')
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$lock = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'pbd\dependencies.lock.json') | ConvertFrom-Json
$qt = Join-Path $repository ($lock.artifacts | Where-Object name -eq 'qtbase').destination
$output = Join-Path $repository 'tmp\qt-window-shell'
New-Item -ItemType Directory -Path $output -Force | Out-Null
$executable = Join-Path $output 'qt_window_shell.exe'
$includes = @('', '\QtCore', '\QtGui', '\QtWidgets') | ForEach-Object { "/I$qt\include$_" }
& $Compiler /nologo /std:c++20 /permissive- /Zc:__cplusplus /EHsc /MD /W4 "/I$repository\rpcs3" $includes (Join-Path $PSScriptRoot 'qt_window_shell_test.cpp') (Join-Path $repository 'rpcs3\Emu\PBD\platform\pbd_environment.cpp') (Join-Path $repository 'rpcs3\Emu\PBD\core\session\pbd_environment_snapshot.cpp') "/Fo:$output\" "/Fe:$executable" /link "/LIBPATH:$qt\lib" Qt6Core.lib Qt6Gui.lib Qt6Widgets.lib user32.lib
if ($LASTEXITCODE -ne 0) { throw 'The Qt window check did not compile.' }
$previous = @{ PATH = $env:PATH; QT_PLUGIN_PATH = $env:QT_PLUGIN_PATH; QT_QPA_PLATFORM = $env:QT_QPA_PLATFORM }
try {
    # Only the Windows platform of Qt creates real windows.
    $env:PATH = "$qt\bin;$env:PATH"
    $env:QT_PLUGIN_PATH = "$qt\plugins"
    $env:QT_QPA_PLATFORM = 'windows'
    & $executable
    if ($LASTEXITCODE -ne 0) { throw 'The Qt window check failed.' }
} finally {
    foreach ($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name, $previous[$name], 'Process') }
}
