param(
    [Parameter(Mandatory = $true)]
    [string]$ExePath
)

$ErrorActionPreference = "Stop"
$TestFile = Join-Path $PSScriptRoot "test_cases.cpp"

if (-not (Test-Path $ExePath)) {
    Write-Error "Executable not found: $ExePath"
    exit 1
}

# Collect expected line numbers marked with EXPECT_CCR001
$lines = Get-Content $TestFile
$expectedLines = @()
for ($i = 0; $i -lt $lines.Count; $i++) {
    foreach ($marker in [regex]::Matches($lines[$i], 'EXPECT_CCR001')) {
        $expectedLines += ($i + 1)
    }
}

Write-Host "Running main test suite against $TestFile (expecting $($expectedLines.Count) diagnostics)..."
$output = & $ExePath --severity=error --nonnull-func=CustomConsume:0 $TestFile 2>&1
$exitCode = $LASTEXITCODE

if ($exitCode -ne 1) {
    Write-Host ($output -join "`n")
    Write-Error "Expected exit code 1 for error diagnostics, got $exitCode"
    exit 1
}

$actualLines = @()
foreach ($line in $output) {
    if ($line -match '\((\d+),\d+\):\s+error\s+CCR001:') {
        $actualLines += [int]$Matches[1]
    }
}

if (($actualLines -join ',') -ne ($expectedLines -join ',')) {
    Write-Host ($output -join "`n")
    throw "Expected CCR001 lines [$expectedLines], got [$actualLines]"
}
Write-Host "PASS: Exact match on all $($expectedLines.Count) expected diagnostics and 0 false positives!" -ForegroundColor Green

# Test --severity=warning exits 0
Write-Host "Testing --severity=warning mode..."
$warnOut = & $ExePath --severity=warning --nonnull-func=CustomConsume:0 $TestFile 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Error "Expected exit code 0 in --severity=warning mode, got $LASTEXITCODE"
    exit 1
}
$warnCount = ($warnOut | Select-String -Pattern 'warning\s+CCR001:').Count
if ($warnCount -ne $expectedLines.Count) {
    Write-Error "Expected $expectedLines.Count warnings, got $warnCount"
    exit 1
}
Write-Host "PASS: --severity=warning emitted $warnCount warnings and exited 0." -ForegroundColor Green

# Test --char-only excludes g_widget->value and g_widget->ping() (2 fewer diagnostics)
Write-Host "Testing --char-only mode..."
$charOut = & $ExePath --char-only --nonnull-func=CustomConsume:0 $TestFile 2>&1
if ($LASTEXITCODE -ne 1) {
    Write-Error "Expected exit code 1 in --char-only mode, got $LASTEXITCODE"
    exit 1
}
$charCount = ($charOut | Select-String -Pattern 'error\s+CCR001:').Count
$expectedCharCount = $expectedLines.Count - 2
if ($charCount -ne $expectedCharCount) {
    Write-Host ($charOut -join "`n")
    Write-Error "Expected $expectedCharCount diagnostics in --char-only mode, got $charCount"
    exit 1
}
Write-Host "PASS: --char-only filtered non-char pointers cleanly ($charCount diagnostics)." -ForegroundColor Green

# Test --list-checks shows both registered checks
Write-Host "Testing --list-checks..."
$listOut = (& $ExePath --list-checks 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $listOut -notmatch '\[x\]\s+global-null-check' -or $listOut -notmatch '\[ \]\s+unsafe-c-string-api') {
    Write-Host $listOut
    Write-Error "--list-checks output did not match expected default check states"
    exit 1
}
Write-Host "PASS: --list-checks reports registered checks accurately." -ForegroundColor Green

# Test --checks=-*,unsafe-c-string-api runs only CCR002 and respects NOLINT(unsafe-c-string-api)
Write-Host "Testing --checks=-*,unsafe-c-string-api..."
$expectedCcr002 = @()
for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match 'EXPECT_CCR002') {
        $expectedCcr002 += ($i + 1)
    }
}
$g2Out = & $ExePath --checks=-*,unsafe-c-string-api $TestFile 2>&1
if ($LASTEXITCODE -ne 1) {
    Write-Host ($g2Out -join "`n")
    Write-Error "Expected exit code 1 for unsafe-c-string-api check, got $LASTEXITCODE"
    exit 1
}
$actualCcr002 = @()
foreach ($line in $g2Out) {
    if ($line -match '\((\d+),\d+\):\s+error\s+CCR002:.*\[unsafe-c-string-api\]') {
        $actualCcr002 += [int]$Matches[1]
    } elseif ($line -match 'CCR001') {
        Write-Error "Unexpected CCR001 diagnostic when global-null-check was disabled: $line"
        exit 1
    }
}
if (($actualCcr002 -join ',') -ne ($expectedCcr002 -join ',')) {
    Write-Host ($g2Out -join "`n")
    Write-Error "Expected CCR002 on line(s) [$($expectedCcr002 -join ',')], got [$($actualCcr002 -join ',')]"
    exit 1
}
Write-Host "PASS: --checks=-*,unsafe-c-string-api matched exact CCR002 line(s) and respected NOLINT." -ForegroundColor Green

# Test --checks=* runs BOTH checks together
Write-Host "Testing --checks=* (all checks combined)..."
$allOut = & $ExePath --checks=* --nonnull-func=CustomConsume:0 $TestFile 2>&1
$allCount = ($allOut | Select-String -Pattern 'error\s+CCR\d+:').Count
$expectedAll = $expectedLines.Count + $expectedCcr002.Count
if ($LASTEXITCODE -ne 1 -or $allCount -ne $expectedAll) {
    Write-Host ($allOut -join "`n")
    Write-Error "Expected $expectedAll total diagnostics with --checks=*, got $allCount (exit=$LASTEXITCODE)"
    exit 1
}
Write-Host "PASS: --checks=* ran all checks in one TU parse ($allCount diagnostics)." -ForegroundColor Green

# Both translation units include the same unsafe inline function.
$common = Join-Path $PSScriptRoot 'msbuild\common'
$headers = & $ExePath --check-headers --fail-on-clang-errors -DCOMMON_CONFIG=42 -DUNSAFE=2 -D_DLL -D_MT `
    "$common\other.cpp" "$common\consumer.cpp" -- -include "$common\globals.h" 2>&1
if ($LASTEXITCODE -ne 1 -or @($headers).Count -ne 1 -or "$headers" -notmatch "globals.h.*CCR001:.*'strlen'") {
    throw "Expected one shared-header diagnostic, got $headers"
}

# A recoverable libclang error must be visible even when a partial AST is available.
$broken = Join-Path $PSScriptRoot 'missing_include.cpp'
$ErrorActionPreference = 'Continue' # Windows PowerShell wraps redirected native stderr in ErrorRecord.
$partial = & $ExePath $broken 2>&1
$partialExit = $LASTEXITCODE
$strict = & $ExePath --fail-on-clang-errors $broken 2>&1
$strictExit = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($partialExit -ne 0 -or "$partial" -notmatch 'warning CCR000:.*missing_header') {
    throw "Expected a visible incomplete-analysis warning, got $partial"
}
if ($strictExit -ne 2 -or "$strict" -notmatch 'error CCR000:.*missing_header') {
    throw "Expected strict parse failure, got $strict"
}
exit 0
