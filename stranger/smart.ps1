param([string]$Package, [string]$Out)
$ErrorActionPreference = 'Continue'; $global:ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force $Out, C:\smart | Out-Null
$log = "$Out\smart.txt"
function Note($text) { $text = ($text | Out-String).TrimEnd(); Write-Host $text; Add-Content $log $text -Encoding UTF8 }
$arch = if ((Get-CimInstance Win32_Processor | Select-Object -First 1).Architecture -eq 12) { 'aarch64' } else { 'x86_64' }
Note "$((Get-CimInstance Win32_OperatingSystem).Caption) $([Environment]::OSVersion.Version) $arch"
Note "EnableSmartScreen policy: $((Get-ItemProperty HKLM:\SOFTWARE\Policies\Microsoft\Windows\System -ErrorAction SilentlyContinue).EnableSmartScreen); Explorer setting: $((Get-ItemProperty HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer -ErrorAction SilentlyContinue).SmartScreenEnabled)"
$tar = "$env:SystemRoot\System32\tar.exe"
& $tar -xf (Get-ChildItem "$Package\*.zip" | Select-Object -First 1).FullName -C C:\smart
curl.exe -sSL -o C:\smart\zig.zip "https://ziglang.org/download/0.14.1/zig-$arch-windows-0.14.1.zip"
Note "mark on a file downloaded with curl: '$((Get-Content C:\smart\zig.zip -Stream Zone.Identifier -ErrorAction SilentlyContinue) -join ' ')'"
& $tar -xf C:\smart\zig.zip -C C:\smart
curl.exe -sSL -o C:\smart\clang.tar.zst "https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.8/clang%2Bllvm-23.1.8-$arch-pc-windows-msvc.tar.zst"
Note (& $tar -xf C:\smart\clang.tar.zst -C C:\smart '*/bin/clang.exe' 2>&1)
$programs = [ordered]@{ tonic = '--version'; clang = '--version'; zig = 'version' }
foreach ($name in $programs.Keys) {
    $exe = Get-ChildItem C:\smart -Recurse -Filter "$name.exe" | Select-Object -First 1
    if (-not $exe) { Note "$name.exe: not found"; continue }
    $signature = Get-AuthenticodeSignature $exe.FullName
    Note "--- $($exe.FullName): signature $($signature.Status) $($signature.SignerCertificate.Subject)"
    foreach ($way in 'unmarked', 'marked', 'Unblock-File') {
        if ($way -eq 'marked') { Set-Content $exe.FullName -Stream Zone.Identifier -Value "[ZoneTransfer]`r`nZoneId=3`r`nHostUrl=https://github.com/" }
        if ($way -eq 'Unblock-File') { Unblock-File $exe.FullName }
        $text = (& $exe.FullName $programs[$name] 2>&1 | Out-String).Trim().Split("`n")[0]; Note "$way, typed: exit $LASTEXITCODE $text"
        $before = @(Get-Process | ForEach-Object Id)
        $job = Start-Job -ArgumentList $exe.FullName, $programs[$name] { param($e, $a) try { $p = Start-Process $e -ArgumentList $a -PassThru -ErrorAction Stop; $p.WaitForExit(); "ended, exit $($p.ExitCode)" } catch { "refused: $_" } }
        $ended = Wait-Job $job -Timeout 25
        if ($ended) { Note "$way, opened: $(Receive-Job $job)" } else {
            Note "$way, opened: nothing after 25 s; new processes:"
            Note (Get-Process | Where-Object { $before -notcontains $_.Id } | Select-Object ProcessName, MainWindowTitle, Path | Format-Table -AutoSize -Wrap)
            Get-Process smartscreen -ErrorAction SilentlyContinue | Stop-Process -Force
        }
        Remove-Job $job -Force
    }
}
exit 0
