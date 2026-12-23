param([string]$Package, [string]$Out, [switch]$SkipUnpack, [string]$Only)
$ErrorActionPreference = 'Continue'; $global:ErrorActionPreference = 'Continue'
$s = $PSScriptRoot; New-Item -ItemType Directory -Force $Out | Out-Null; $Out = (Resolve-Path $Out).Path; $Package = (Resolve-Path $Package).Path
$log = "$Out\setup.txt"
function Note($text) { $text = ($text | Out-String).TrimEnd(); Write-Host $text; Add-Content $log $text -Encoding UTF8 }
$zip = Get-ChildItem "$Package\*.zip" | Select-Object -First 1; $name = $zip.BaseName
Note "system: $((Get-CimInstance Win32_OperatingSystem).Caption) $([Environment]::OSVersion.Version), PowerShell $($PSVersionTable.PSVersion)"
$wanted = (Get-Content "$($zip.FullName).sha256").Split(' ')[0]
Note "checksum equal: $((Get-FileHash $zip.FullName).Hash -eq $wanted)"
$files = 'HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem'
Note "LongPathsEnabled as the runner has it: $((Get-ItemProperty $files).LongPathsEnabled); set to 0, a new Windows' default"
Set-ItemProperty $files LongPathsEnabled 0

Note '--- mark of the web'
Set-Content -Path $zip.FullName -Stream Zone.Identifier -Value "[ZoneTransfer]`r`nZoneId=3`r`nHostUrl=https://github.com/"
$unpackers = @{
    tar = { param($d) & "$env:SystemRoot\System32\tar.exe" -xf $zip.FullName -C $d }
    expand = { param($d) & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command "Expand-Archive -LiteralPath '$($zip.FullName)' -DestinationPath '$d'" }
    explorer = { param($d) $shell = New-Object -ComObject Shell.Application; $shell.NameSpace($d).CopyHere($shell.NameSpace($zip.FullName).Items(), 0x614) }
}
$jobs = foreach ($n in $(if ($SkipUnpack) { @() } else { $unpackers.Keys })) {
    Start-Job -Name $n -ArgumentList $n, $unpackers[$n].ToString(), $zip.FullName, $name {
        param($n, $body, $path, $name)
        $zip = Get-Item $path; $d = "C:\unpacked\$n"; New-Item -ItemType Directory -Force $d | Out-Null
        $clock = [Diagnostics.Stopwatch]::StartNew(); $said = (& ([scriptblock]::Create($body)) $d 2>&1 | Out-String); $took = [int]$clock.Elapsed.TotalSeconds
        $exe = "$d\$name\tonic.exe"
        $mark = (Get-Content $exe -Stream Zone.Identifier -ErrorAction SilentlyContinue) -join ' '
        "${n}: ${took}s, $((Get-ChildItem $d -Recurse).Count) entries, tonic.exe mark: '$mark' $said"
        $text = (& $exe --version 2>&1 | Out-String); "  typed: exit $LASTEXITCODE $($text.Split("`n")[0])"
        Set-Content "$d\hello.c" '#include <stdio.h>
int main(void) { puts("marked"); return 0; }'
        $env:TONIC_GLOBAL_CACHE_DIR = "$d\cache"
        $text = (& $exe cc "$d\hello.c" -o "$d\hello.exe" 2>&1 | Out-String); $code = $LASTEXITCODE
        "  compile: exit $code $text run: $(& "$d\hello.exe")"
        $p = $null; try { $p = Start-Process $exe -ArgumentList '--version' -PassThru; if ($p.WaitForExit(20000)) { "  opened by the shell: exit $($p.ExitCode)" } else { '  opened by the shell: still waiting after 20 s'; $p.Kill() } } catch { "  opened by the shell: $_" }
    }
}
if ($jobs) { $jobs | Wait-Job -Timeout 420 | Out-Null }
foreach ($j in $jobs) { Note "[$($j.Name): $($j.State)]"; Note (Receive-Job $j 2>&1); Remove-Job $j -Force }

Note '--- installs'
$tree = "C:\tonic\$name"; New-Item -ItemType Directory -Force C:\tonic | Out-Null
tar.exe -xf $zip.FullName -C C:\tonic
$letters = 'my tools ' + [char]0xE9 + ' ' + [char]0x7A7A + ' ' + [char]0x442
$odd = "C:\Program Files\$letters"; New-Item -ItemType Directory -Force $odd | Out-Null
robocopy $tree "$odd\$name" /e /mt:16 /njh /njs /nfl /ndl | Out-Null
robocopy $tree C:\tonic\newer /e /mt:16 /njh /njs /nfl /ndl | Out-Null
Copy-Item "$s\..\cmake\tonic.cmake" C:\tonic\newer\cmake\tonic.cmake -Force
New-Item -ItemType Directory -Force C:\links, C:\deepinstall | Out-Null
New-Item -ItemType SymbolicLink C:\links\tonic.exe -Target "$tree\tonic.exe" | Out-Null
New-Item -ItemType SymbolicLink C:\links\folder -Target $tree | Out-Null
New-Item -ItemType Junction C:\links\junction -Target $tree | Out-Null
foreach ($n in $(if ($SkipUnpack) { @(200) } else { 130, 200 })) {
    $d = "C:\deepinstall\p$n"; $d += '\' + ('i' * ($n - $d.Length - 1)); [IO.Directory]::CreateDirectory("\\?\$d") | Out-Null
    foreach ($way in $(if ($SkipUnpack) { @('tar') } else { 'tar', 'expand' })) {
        $said = (& ([scriptblock]::Create($unpackers[$way].ToString())) $d 2>&1 | Out-String); $code = $LASTEXITCODE
        Note "unpack with $way into a folder of $n characters: exit $code, $(@(Get-ChildItem $d -Recurse -Force -ErrorAction SilentlyContinue).Count) entries; $($said.Substring(0, [Math]::Min(700, $said.Length)))"
        if ($way -eq 'tar') { [IO.Directory]::CreateDirectory("$d-x") | Out-Null; $d = "$d-x" }
    }
}

Note '--- tools for CMake, then hide the compilers'
New-Item -ItemType Directory -Force C:\visit-tools\ninja | Out-Null
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source; Note "cmake: $cmake"
if ($cmake) { robocopy (Split-Path (Split-Path $cmake)) C:\visit-tools\cmake /e /mt:16 /njh /njs /nfl /ndl | Out-Null }
$machine = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'winarm64' } else { 'win' }
Invoke-WebRequest "https://github.com/ninja-build/ninja/releases/download/v1.12.1/ninja-$machine.zip" -OutFile C:\visit-tools\ninja.zip -UseBasicParsing; Expand-Archive C:\visit-tools\ninja.zip C:\visit-tools\ninja
$hidden = @()
foreach ($p in 'C:\Program Files\Microsoft Visual Studio','C:\Program Files (x86)\Microsoft Visual Studio','C:\Program Files (x86)\Windows Kits','C:\Program Files\LLVM','C:\mingw64','C:\mingw32','C:\msys64','C:\Strawberry') {
    if (Test-Path $p) { try { Rename-Item $p "$(Split-Path $p -Leaf).hidden" -ErrorAction Stop; $hidden += $p; Note "hidden: $p" } catch { Note "NOT hidden: $p ($_)" } }
}

Note '--- a small disk and a locked folder'
"create vdisk file=C:\small.vhd maximum=64`nselect vdisk file=C:\small.vhd`nattach vdisk`ncreate partition primary`nformat fs=ntfs quick`nassign letter=T" | Set-Content C:\disk.txt -Encoding ASCII
Note (diskpart /s C:\disk.txt)
New-Item -ItemType Directory -Force C:\locked | Out-Null; icacls C:\locked /inheritance:r /grant 'Administrators:(OI)(CI)F' | Out-Null

Note '--- another user without a network'
$secret = [Guid]::NewGuid().ToString('N').Substring(0, 12) + 'aA1!'
$secure = ConvertTo-SecureString $secret -AsPlainText -Force
New-LocalUser visitor -Password $secure | Out-Null; Add-LocalGroupMember -SID S-1-5-32-545 -Member visitor -ErrorAction SilentlyContinue
$sid = (Get-LocalUser visitor).SID.Value
Set-NetFirewallProfile -All -Enabled True
New-NetFirewallRule -DisplayName 'visitor has no network' -Direction Outbound -Action Block -LocalUser "D:(A;;CC;;;$sid)" | Out-Null
icacls $Out /grant 'visitor:(OI)(CI)F' /t /q | Out-Null; icacls T:\ /grant 'visitor:(OI)(CI)F' /q | Out-Null
New-Item -ItemType Directory -Force C:\scripts | Out-Null; Copy-Item -Recurse "$s\*" C:\scripts
$as = New-Object Management.Automation.PSCredential("$env:COMPUTERNAME\visitor", $secure)
$waiting = [Collections.Queue]@($(if ($Only) { $Only } else { 'targets', 'readme', 'place', 'race', 'wrong', 'cmake' })); $running = @()
$clock = [Diagnostics.Stopwatch]::StartNew()
while (($waiting.Count -or $running.Count) -and $clock.Elapsed.TotalMinutes -lt 70) {
    while ($waiting.Count -and $running.Count -lt 2) {
        $part = $waiting.Dequeue()
        $arguments = "-NoProfile -ExecutionPolicy Bypass -File C:\scripts\user.ps1 -Part $part -Tree $tree -S C:\scripts -Out $Out -Tools C:\visit-tools"
        try { $p = Start-Process powershell.exe -Credential $as -LoadUserProfile -WorkingDirectory C:\ -ArgumentList $arguments -PassThru -RedirectStandardOutput "$Out\$part.stdout.txt" -RedirectStandardError "$Out\$part.stderr.txt" -ErrorAction Stop; $null = $p.Handle; $running += $p; Note "started $part" } catch { Note "NOT started: $part ($_)" }
    }
    Start-Sleep 2; $running = @($running | Where-Object { -not $_.HasExited })
}
foreach ($p in $running) { Note "still running after 70 minutes: $($p.Id)"; taskkill.exe /T /F /PID $p.Id }

if (-not $Only -and (Get-Command docker -ErrorAction SilentlyContinue)) {
    Note '--- Windows containers, no network'
    $line = 'C:\t\tonic.exe --version && copy C:\s\src\*.* C:\Users\Public >nul && cd C:\Users\Public && set TONIC_GLOBAL_CACHE_DIR=C:\Users\Public\cache&& C:\t\tonic.exe cc hello.c -o h.exe && h.exe && C:\t\tonic.exe c++ app.cpp -o a.exe && a.exe'
    foreach ($image in 'servercore:ltsc2025', 'nanoserver:ltsc2025', 'servercore:ltsc2022', 'servercore:ltsc2019', 'servercore:ltsc2016') {
        foreach ($isolation in 'process', 'hyperv') {
            $text = (docker run --rm --isolation=$isolation --network none -v "${tree}:C:\t:ro" -v 'C:\scripts:C:\s:ro' "mcr.microsoft.com/windows/$image" cmd /c "ver && $line" 2>&1 | Out-String); $code = $LASTEXITCODE
            Note "[$image, $isolation] exit $code"; Note ($text.Substring([Math]::Max(0, $text.Length - 900)))
            if ($code -eq 0) { break }
        }
    }
}
foreach ($p in $hidden) { Rename-Item "$p.hidden" (Split-Path $p -Leaf) -ErrorAction SilentlyContinue }
Get-ChildItem "$Out\*.table.txt" | ForEach-Object { Write-Host "--- $($_.Name)"; Get-Content $_.FullName | Write-Host }
