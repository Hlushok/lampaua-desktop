$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$scriptText = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'prepare-electron-runtime.ps1') -Raw
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseInput($scriptText, [ref]$null, [ref]$errors)
if ($errors.Count) { throw 'Invalid Electron preparation script' }
$definition = $ast.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Expand-ElectronRuntime' }, $true)
if (!$definition) { throw 'Missing compatible Electron extraction helper' }
Invoke-Expression $definition.Extent.Text
Add-Type -AssemblyName System.IO.Compression.FileSystem
$cacheRoot = [System.IO.Path]::GetFullPath((Join-Path $root '.cache'))
$cache = [System.IO.Path]::GetFullPath((Join-Path $cacheRoot "electron-extraction-$([guid]::NewGuid())"))
if (!$cache.StartsWith($cacheRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) { throw 'Test path escapes workspace' }
try {
    $source = Join-Path $cache 'source'
    New-Item -ItemType Directory -Path (Join-Path $source 'nested') -Force | Out-Null
    $content = [byte[]](0, 1, 2, 127, 128, 255)
    [System.IO.File]::WriteAllBytes((Join-Path $source 'nested/runtime.bin'), $content)
    $archive = Join-Path $cache 'runtime.zip'
    [System.IO.Compression.ZipFile]::CreateFromDirectory($source, $archive)
    $destination = Join-Path $cache 'destination'
    Expand-ElectronRuntime $archive $destination
    $actual = [System.IO.File]::ReadAllBytes((Join-Path $destination 'nested/runtime.bin'))
    if ([Convert]::ToBase64String($actual) -ne [Convert]::ToBase64String($content)) { throw 'Extracted bytes changed' }
    $failed = $false
    try { Expand-ElectronRuntime $archive $destination } catch { $failed = $true }
    if (!$failed) { throw 'Existing runtime files must not be silently overwritten' }
    $corrupt = Join-Path $cache 'corrupt.zip'
    [System.IO.File]::WriteAllText($corrupt, 'not a zip')
    $failed = $false
    try { Expand-ElectronRuntime $corrupt (Join-Path $cache 'corrupt-output') } catch { $failed = $true }
    if (!$failed) { throw 'Corrupt runtime archive was accepted' }
    Write-Output "Electron ZIP extraction, original bytes and rejection verified in PowerShell $($PSVersionTable.PSVersion)"
} finally {
    if ([System.IO.Path]::GetFullPath($cache) -ne $cache -or !$cache.StartsWith($cacheRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe test cleanup path' }
    Remove-Item -LiteralPath $cache -Recurse -Force
}
