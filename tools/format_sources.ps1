# Formats include/, src/ and tests/ with clang-format (PowerShell twin of format_sources.sh). ASCII only (Windows PowerShell 5.1).
#   .\tools\format_sources.ps1 -ClangFormat <exe>           format (writes the files, UTF-8 without BOM, LF line endings)
#   .\tools\format_sources.ps1 -ClangFormat <exe> -Check    check without writing anything (clang-format --dry-run --Werror):
#                                                           exit code 0 if everything is formatted, 1 if not, 2 if the tool is missing.
# Checking only the changed lines (--base <rev>) exists in format_sources.sh only.
param(
    [Parameter(Mandatory = $true)]
    [string]$ClangFormat,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$extensions = @('*.h', '*.hpp', '*.c', '*.cpp')
$roots = @('include', 'src', 'tests')

if ($Check -and -not (Get-Command $ClangFormat -ErrorAction SilentlyContinue)) {
    Write-Error "format_sources.ps1: clang-format not found ($ClangFormat)" -ErrorAction Continue
    exit 2
}

$checked = 0
$failed = 0
foreach ($root in $roots) {
    $fullRoot = Join-Path $repoRoot $root
    if (-not (Test-Path -LiteralPath $fullRoot)) {
        continue
    }

    Get-ChildItem -LiteralPath $fullRoot -Recurse -File -Include $extensions | ForEach-Object {
        if ($Check) {
            & $ClangFormat --dry-run --Werror $_.FullName
            if ($LASTEXITCODE -ne 0) { $script:failed++ }
            $script:checked++
        } else {
            $formatted = & $ClangFormat $_.FullName
            [System.IO.File]::WriteAllText($_.FullName, ($formatted -join "`n") + "`n", $utf8NoBom)
        }
    }
}

if ($Check) {
    if ($failed -gt 0) {
        Write-Host "format_sources.ps1: $failed of $checked file(s) not formatted"
        exit 1
    }
    Write-Host "format_sources.ps1: $checked file(s) checked, formatting correct"
}
