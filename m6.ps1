# Optional local paths for Windows. Changes to the environment last one invocation.
$ErrorActionPreference = 'Stop'
$paths = Join-Path $PSScriptRoot 'm6.local.json'
$config = if (Test-Path -LiteralPath $paths) { Get-Content -LiteralPath $paths -Raw -Encoding UTF8 | ConvertFrom-Json }
$python = if ($config.python) { $config.python } else { 'python' }
$oldPath, $oldWatcom, $oldTmp, $oldTemp = $env:PATH, $env:WATCOM, $env:TMP, $env:TEMP
try {
    $fs = New-Object -ComObject Scripting.FileSystemObject
    if ($config.watcom) { $env:WATCOM = $config.watcom }
    if ($env:WATCOM -and (Test-Path -LiteralPath $env:WATCOM -PathType Container)) {
        $dir = $fs.GetFolder($env:WATCOM).ShortPath
        $env:WATCOM = $dir.Replace('\', '/')
        $env:PATH = "$dir\binnt64;$dir\binnt;$env:PATH"
    }
    if ($config.mingw -and (Test-Path -LiteralPath $config.mingw -PathType Container)) {
        $dir = $fs.GetFolder($config.mingw).ShortPath
        $env:PATH = "$dir\bin;$env:PATH"
    }
    # Old tools need ASCII paths even when the Windows profile uses Unicode.
    $env:TMP = $env:TEMP = $fs.GetFolder($env:TEMP).ShortPath
    & $python -B (Join-Path $PSScriptRoot 'm6.py') @args
    $result = $LASTEXITCODE
} finally {
    $env:PATH, $env:WATCOM, $env:TMP, $env:TEMP = $oldPath, $oldWatcom, $oldTmp, $oldTemp
}
exit $result
