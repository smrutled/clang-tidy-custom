param([string]$MSBuild, [string]$ExePath, [string]$WorkDir)
$ErrorActionPreference = 'Stop'
$fixture = Join-Path $PSScriptRoot 'msbuild'
$root = (Resolve-Path "$PSScriptRoot\..").Path
New-Item -ItemType Directory -Force $WorkDir | Out-Null
Copy-Item "$fixture\common" $WorkDir -Recurse -Force
Copy-Item "$fixture\Directory.Build.props","$fixture\parallel.proj" $WorkDir -Force
foreach ($name in 'safe','unsafe') {
    New-Item -ItemType Directory -Force "$WorkDir\$name" | Out-Null
    Copy-Item "$fixture\app\probe.vcxproj" "$WorkDir\$name" -Force
}

function Test-Build($project, $target, $expectedExit, $pattern, $count, $options) {
    $output = & $MSBuild "$WorkDir\$project" /nologo /m:2 /nr:false /v:minimal "/t:$target" `
        /p:Configuration=Release /p:Platform=x64 "/p:CppCustomRulesRoot=$root" `
        "/p:CppCustomRulesExe=$ExePath" @options 2>&1
    $exitCode = $LASTEXITCODE
    $log = $output -join "`n"
    $hits = [regex]::Matches($log, '(error|warning) CCR001:').Count
    if ($exitCode -ne $expectedExit -or $hits -ne $count -or $log -notmatch $pattern -or $log -match 'CCR000:') {
        Write-Host $log
        throw "$project $options expected exit $expectedExit and $count findings matching $pattern"
    }
    Write-Host "PASS $project $options"
}

$project = 'safe\probe.vcxproj'
Test-Build 'parallel.proj' Rebuild 0 "consumer.cpp.*warning CCR001:.*'strlen'.*unsafe\\probe.vcxproj" 1 @('/p:CppCustomRulesSeverity=warning')
Test-Build $project Rebuild 1 "consumer.cpp.*error CCR001:.*'strlen'" 1 @('/p:Unsafe=1')
Test-Build $project Rebuild 0 'probe.exe' 0 @('/p:Unsafe=2')
Test-Build $project RunCppCustomRules 1 'globals.h.*error CCR001:' 1 @('/p:Unsafe=2','/p:CppCustomRulesExtraArgs=--check-headers --fail-on-clang-errors')
Test-Build $project RunCppCustomRules 0 '^\s*$' 0 @('/p:SkipSources=true')
Test-Build $project Rebuild 0 'probe.exe' 0 @('/p:Unsafe=1','/p:EnableCppCustomRules=false')
