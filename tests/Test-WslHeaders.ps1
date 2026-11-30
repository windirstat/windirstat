$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$temporary = Join-Path $repo 'Build\Temp'
$cache = Join-Path $temporary ('WslHeaders-Test-' + [guid]::NewGuid().ToString('N'))
$script = Join-Path $repo 'windirstat\Build\Download Linux Headers.ps1'
$stamp = Join-Path $cache '.complete'
try {
    # An interrupted extraction leaves stale content and no completion stamp.
    $directory = [IO.Directory]::CreateDirectory((Join-Path $cache 'x86_64\cpp'))
    $stale = Join-Path $directory.FullName 'stale.h'
    [IO.File]::WriteAllText($stale, '')
    & $script -Path $cache
    foreach ($architecture in 'x86_64', 'aarch64') {
        foreach ($header in 'linux\stat.h', 'cpp\span') {
            if (-not [IO.File]::Exists((Join-Path $cache "$architecture\$header"))) {
                throw "The rebuilt cache is missing $architecture/$header."
            }
        }
    }
    if ([IO.File]::Exists($stale)) { throw 'The rebuilt cache contains a stale header.' }

    # A complete cache preserves timestamps and does not download packages again.
    $timestamp = (Get-Item -LiteralPath $stamp).LastWriteTimeUtc
    $output = & $script -Path $cache 6>&1
    if ($output -or (Get-Item -LiteralPath $stamp).LastWriteTimeUtc -ne $timestamp) {
        throw 'A complete cache was downloaded again.'
    }

    Write-Host 'PASS: header cache reuse, interrupted-download recovery, and stale-file cleanup.'
} finally {
    $resolved = [IO.Path]::GetFullPath($cache)
    if (-not $resolved.StartsWith($temporary + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The test cache is outside the temporary directory.'
    }
    if (Test-Path -LiteralPath $resolved) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}
