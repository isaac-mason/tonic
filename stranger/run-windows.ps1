param([string]$From, [string]$Out)
New-Item -ItemType Directory -Force $Out | Out-Null
$archs = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64' -or $env:RUNNER_ARCH -eq 'ARM64') { 'aarch64', 'x86_64' } else { , 'x86_64' }
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($h in Get-ChildItem $From -Directory) { foreach ($a in $archs) {
    $programs = @(Get-ChildItem "$($h.FullName)\out\$a-windows-gnu\*.exe") + @(Get-Item "$($h.FullName)\out\cmake\$a-windows-gnu\bin\demo.exe" -ErrorAction SilentlyContinue)
    if ($programs.Count -lt 4) { Add-Content "$Out\runs.txt" "$($h.Name) ${a}: only $($programs.Count) programs" }
    foreach ($p in $programs) { $text = (& $p.FullName 2>&1 | Out-String).Trim(); Add-Content "$Out\runs.txt" "$($h.Name) $a $($p.Name) | exit $LASTEXITCODE | $text" }
} }
Get-Content "$Out\runs.txt"
