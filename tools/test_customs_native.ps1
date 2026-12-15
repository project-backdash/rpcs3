param(
    # The restored googletest package folder of a dependency-complete checkout.
    [Parameter(Mandatory)][string]$Dependencies,
    [Parameter(Mandatory)][string]$NativeDependencies,
    [string]$Output = (Join-Path $env:TEMP 'pbd-customs-native-tests')
)
$ErrorActionPreference = 'Stop'
if (-not $NativeDependencies) { $NativeDependencies = Split-Path -Parent (Split-Path -Parent $Dependencies) }
# Picture and publication checks use the production logger, codecs and filesystem dependencies.
# Build rpcs3_test for the source revision first; keep its library and runtime recipe in the project file.
$tests = Join-Path $NativeDependencies 'build\lib\Release-x64\rpcs3_test.exe'
if (-not (Test-Path -LiteralPath $tests)) { throw 'Build rpcs3_test first or pass -NativeDependencies with that build.' }
[IO.Directory]::CreateDirectory($Output) | Out-Null
$Output = (Resolve-Path -LiteralPath $Output).Path
$previousPath = $env:PATH
$env:PATH = (Join-Path $NativeDependencies 'bin') + ';' + $env:PATH
# Fixture paths are resolved from the native output folder and its parents.
Push-Location (Split-Path -Parent $tests)
try {
    & $tests '--gtest_filter=PbdCostume*:PbdCustom*:PbdMatchBind.*:PbdPeerConformance.*:PbdPeerInputTrace.*:PbdPeerMessage.*:PbdReplayFileParserAudit.*:PbdReplayJournal.*:PbdSetChannel.*:PbdSpectatorChannel.*' "--gtest_output=xml:$Output\results.xml" 2>&1 | Tee-Object -FilePath (Join-Path $Output 'test.log')
    if ($LASTEXITCODE) { throw 'Native customs tests failed.' }
}
finally {
    Pop-Location
    $env:PATH = $previousPath
}
