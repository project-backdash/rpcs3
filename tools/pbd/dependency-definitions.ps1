# The directory tree pins every dependency definition and submodule revision, not only changed paths.
function Assert-PbdDependencyDefinitions([string]$Repository, $Lock) {
    $upstreamFiles = @('.gitmodules', 'llvm.lock', '.ci/setup-windows.sh', '.github/workflows/rpcs3.yml')
    $all = @('3rdparty') + $upstreamFiles
    $expected = [string]$Lock.thirdparty_tree
    if ($expected -cnotmatch '^[0-9a-f]{40}$') { throw 'Missing reviewed third-party tree in the dependency lock' }
    $actual = & git -C $Repository rev-parse --verify 'HEAD:3rdparty'
    if ($LASTEXITCODE -ne 0 -or $actual -cne $expected) { throw 'Third-party tree differs from the dependency lock' }
    & git -C $Repository diff --quiet --ignore-submodules=none $Lock.rpcs3_commit HEAD -- @upstreamFiles
    if ($LASTEXITCODE -ne 0) { throw 'Upstream dependency metadata changed' }
    & git -C $Repository diff --cached --quiet --ignore-submodules=none HEAD -- @all
    if ($LASTEXITCODE -ne 0) { throw 'Dependency definitions have staged changes' }
    & git -C $Repository diff --quiet --ignore-submodules=none -- @all
    if ($LASTEXITCODE -ne 0) { throw 'Dependency definitions have unstaged changes' }
}
