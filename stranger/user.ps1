param([string]$Part, [string]$Tree, [string]$S, [string]$Out, [string]$Tools)
$ErrorActionPreference = 'Continue'
$log = Join-Path $Out "$Part.log.txt"; $table = Join-Path $Out "$Part.table.txt"
$utf8 = New-Object Text.UTF8Encoding $false
$arch = if ((Get-CimInstance Win32_Processor | Select-Object -First 1).Architecture -eq 12) { 'aarch64' } else { 'x86_64' }
$work = Join-Path $env:TEMP "w-$Part"; New-Item -ItemType Directory -Force $work | Out-Null; Set-Location $work
Copy-Item "$S\src\*" .
foreach ($n in 'INCLUDE','LIB','LIBPATH','CC','CXX','VSINSTALLDIR') { Remove-Item "env:$n" -ErrorAction SilentlyContinue }
$system = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
$env:PATH = "$Tree;$system"
function Section($text) { [IO.File]::AppendAllText($log, "`r`n==================== $text`r`n", $utf8) }
$script:count = 0
function T($label, $want, $line, $needle = '', $limit = 600) {
    $script:count++; $file = Join-Path $work "out.$($script:count).tmp"
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = "$env:SystemRoot\System32\cmd.exe"
    $info.Arguments = "/d /s /c `"($line) > `"$file`" 2>&1 < nul`""
    $info.UseShellExecute = $false; $info.WorkingDirectory = (Get-Location).Path
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $p = [Diagnostics.Process]::Start($info)
    $ended = $p.WaitForExit($limit * 1000)
    if (-not $ended) { & "$env:SystemRoot\System32\taskkill.exe" /T /F /PID $p.Id | Out-Null }
    $code = if ($ended) { $p.ExitCode } else { 'timeout' }
    $text = ''; if (Test-Path $file) { $text = [IO.File]::ReadAllText($file, $utf8) }
    $verdict = 'ok'
    if ($want -eq 'any') { $verdict = 'note' }
    elseif ($want -eq '0') { if ($code -ne 0) { $verdict = 'BAD' } }
    elseif ($code -eq 'timeout' -or $code -lt 1 -or $code -gt 125) { $verdict = 'BAD' }
    if ($needle -and -not $text.Contains($needle)) { $verdict = 'BAD-text' }
    $lines = $text -split "`r?`n"
    $shown = ($lines | Select-Object -First 40 | ForEach-Object { if ($_.Length -gt 600) { $_.Substring(0, 600) } else { $_ } }) -join "`r`n"
    if ($lines.Count -gt 40) { $shown += "`r`n... ($($lines.Count) lines)" }
    $seconds = [int]$clock.Elapsed.TotalSeconds
    [IO.File]::AppendAllText($log, "`r`n### $label [$verdict, wanted $want]`r`n> $line`r`n$shown`r`n[exit $code, ${seconds}s]`r`n", $utf8)
    [IO.File]::AppendAllText($table, ("{0,-9} exit {1,-11} {2,4}s  {3}`r`n" -f $verdict, $code, $seconds, $label), $utf8)
}
$all = 'x86_64-linux-musl','aarch64-linux-musl','x86_64-linux-gnu','aarch64-linux-gnu','x86_64-macos','aarch64-macos','x86_64-windows-gnu','aarch64-windows-gnu'
Section "$Part as $(whoami), tree $Tree"
T 'who, and where the cache goes' 0 'whoami & echo %LOCALAPPDATA% & echo %TEMP% & ver'
T 'the network is blocked for this user' fail 'curl.exe -sS -m 15 -o nul https://github.com'
T 'no other compiler on PATH' any 'where cl gcc g++ clang clang++ cc c++ link lld-link make ninja cmake python perl'
T 'no other compiler in the usual places' any 'dir /b "C:\Program Files\Microsoft Visual Studio" "C:\Program Files (x86)\Microsoft Visual Studio" "C:\Program Files (x86)\Windows Kits" "C:\Program Files\LLVM" C:\mingw64 C:\msys64 C:\Strawberry'
switch ($Part) {
'readme' {
    T 'tonic alone' fail 'tonic'
    T 'tonic --version' 0 'tonic --version'
    T 'tonic --help' any 'tonic --help'
    T 'README line 1' 0 'tonic cc -target aarch64-macos hello.c -o hello'
    T 'README line 2' 0 'tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe'
    foreach ($c in 'ld.lld','ld64.lld','lld-link','wasm-ld','ar','ranlib','dlltool','lib','objcopy','rc','clang-scan-deps') {
        T "tonic $c alone" any "tonic $c"
        T "tonic $c --help" 0 "tonic $c --help"
    }
    T 'README clang-scan-deps line' 0 'tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o' '"rules"'
    T 'without -target: C' 0 'tonic cc hello.c -o native.exe && native.exe' 'hello from C'
    T 'without -target: C++' 0 'tonic c++ app.cpp -o nativexx.exe && nativexx.exe' 'hello from C++'
    T 'without -target, -o without .exe' any 'tonic cc hello.c -o plain && dir /b plain* && plain'
    T 'without -o' any 'tonic cc hello.c && dir /b a.*'
    T 'ar, ranlib, objcopy at work' 0 'tonic cc -c add.c -o add.o && tonic ar rcs libadd.a add.o && tonic ranlib libadd.a && tonic ar t libadd.a && tonic objcopy --strip-all native.exe stripped.exe && stripped.exe'
    T 'default cache place' 0 'dir /b "%LOCALAPPDATA%\tonic"'
    T 'chosen cache place' 0 'set "TONIC_GLOBAL_CACHE_DIR=%CD%\mycache"&& tonic cc hello.c -o h2.exe && dir /b mycache'
    Section 'README lines typed in Windows PowerShell'
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\pscache"
    $typed = @(
        { tonic cc -target aarch64-macos hello.c -o hello },
        { tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe },
        { tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o },
        { tonic cc -target nonsense hello.c -o x })
    foreach ($b in $typed) { $text = (& $b 2>&1 | Out-String); [IO.File]::AppendAllText($log, "`r`nPS> $b`r`n$text[exit $LASTEXITCODE]`r`n", $utf8); [IO.File]::AppendAllText($table, "note      exit $LASTEXITCODE  PowerShell: $b`r`n", $utf8) }
}
'targets' {
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\cache"
    foreach ($target in $all) {
        $x = if ($target -like '*windows*') { '.exe' } else { '' }
        $d = "$Out\out\$target"; New-Item -ItemType Directory -Force $d | Out-Null
        T "$target C" 0 "tonic cc -target $target hello.c -o $d\hello$x"
        T "$target C++ (first use)" 0 "tonic c++ -target $target app.cpp -o $d\app$x"
        T "$target C++ (again)" 0 "tonic c++ -O2 -target $target app.cpp -o $d\app-O2$x"
    }
    foreach ($a in 'x86_64','aarch64') { $d = "$Out\out\$a-linux-gnu.2.17"; New-Item -ItemType Directory -Force $d | Out-Null; T "$a glibc 2.17 C++" 0 "tonic c++ -target $a-linux-gnu.2.17 app.cpp -o $d\app" }
    foreach ($bits in 32, 64) {
        $d = "$Out\out\wasm$bits-freestanding"; New-Item -ItemType Directory -Force $d | Out-Null
        T "wasm$bits hello.c as for the others" any "tonic cc -target wasm$bits-freestanding hello.c -o hello.wasm"
        T "wasm$bits a function, linked by hand" 0 "tonic cc -target wasm$bits-freestanding -nostdlib -Wl,--no-entry -Wl,--export=add add.c -o $d\add.wasm"
    }
    $base = "$Out\out\"
    $sums = Get-ChildItem -Recurse -File $base | ForEach-Object { (Get-FileHash $_.FullName).Hash.ToLower() + '  ' + $_.FullName.Substring($base.Length).Replace('\', '/') }
    [IO.File]::WriteAllText("$Out\digests.txt", (($sums -join "`n") + "`n"), $utf8)
}
'place' {
    $letters = 'my tools ' + [char]0xE9 + ' ' + [char]0x7A7A + ' ' + [char]0x442
    $odd = "C:\Program Files\$letters\" + (Split-Path $Tree -Leaf)
    $env:PATH = $system; $env:TONIC_GLOBAL_CACHE_DIR = "$work\c"
    T 'the folder is read-only' fail "echo x > `"$odd\probe`""
    T 'C and C++ from there' 0 "`"$odd\tonic.exe`" cc hello.c -o h.exe && h.exe && `"$odd\tonic.exe`" c++ app.cpp -o a.exe && a.exe" 'hello from C++'
    T 'through a link to the program' 0 "C:\links\tonic.exe c++ app.cpp -o a2.exe && a2.exe && fc /b a.exe a2.exe" 'hello from C++'
    T 'through a link to the folder' 0 "C:\links\folder\tonic.exe c++ app.cpp -o a3.exe && a3.exe && fc /b a.exe a3.exe" 'hello from C++'
    T 'through a junction' 0 "C:\links\junction\tonic.exe c++ app.cpp -o a4.exe && a4.exe && fc /b a.exe a4.exe" 'hello from C++'
    New-Item -ItemType Directory "dir $letters" | Out-Null; Copy-Item hello.c "dir $letters\h$([char]0xE9)llo w.c"
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\dir $letters\cache"
    T 'source, cache and output with spaces and letters' 0 "`"$odd\tonic.exe`" cc `"dir $letters\h$([char]0xE9)llo w.c`" -o `"dir $letters\prog ram.exe`" && `"dir $letters\prog ram.exe`"" 'hello from C'
    Remove-Item env:TONIC_GLOBAL_CACHE_DIR
    T 'without LOCALAPPDATA and HOME' any "set LOCALAPPDATA=&& set HOME=&& `"$odd\tonic.exe`" cc hello.c -o h6.exe && h6.exe"
    Section 'long paths, LongPathsEnabled = 0'
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\c"
    T 'the setting' 0 'reg query HKLM\SYSTEM\CurrentControlSet\Control\FileSystem /v LongPathsEnabled'
    foreach ($length in 200, 245, 259, 300) {
        $deep = "$work\deep$length"; while ($deep.Length + 41 -lt $length) { $deep += '\' + ('d' * 38) }
        $deep += '\' + ('e' * [Math]::Max(1, $length - $deep.Length - 9))
        [IO.Directory]::CreateDirectory("\\?\$deep") | Out-Null; [IO.File]::Copy("$work\hello.c", "\\?\$deep\hello.c")
        T "source and object in a path of $("$deep\hello.c".Length) characters" any "C:\links\folder\tonic.exe cc -c $deep\hello.c -o $deep\hello.o"
        T "program in a path of $("$deep\hello.c".Length) characters" any "C:\links\folder\tonic.exe cc hello.c -o $deep\h.exe && echo linked"
        $env:TONIC_GLOBAL_CACHE_DIR = "$deep\c"
        T "cache in a path of $("$deep\c".Length) characters" any "C:\links\folder\tonic.exe cc hello.c -o lc.exe && lc.exe"
        T "cache there, C++" any "C:\links\folder\tonic.exe c++ app.cpp -o lcc.exe && lcc.exe"
        $env:TONIC_GLOBAL_CACHE_DIR = "$work\c"
    }
    foreach ($place in Get-ChildItem C:\deepinstall -Directory) {
        $exe = (Get-ChildItem $place.FullName -Recurse -Filter tonic.exe | Select-Object -First 1).FullName
        T "installed in a folder of $((Split-Path $exe).Length) characters" any "`"$exe`" cc hello.c -o li.exe && li.exe && `"$exe`" c++ app.cpp -o lii.exe && lii.exe"
    }
}
'race' {
    foreach ($case in @(2, "$arch-windows-gnu"), @(2, "$arch-windows-gnu"), @(8, 'x86_64-linux-musl')) {
        $n, $target = $case; $cache = "$work\r$(Get-Random)"; $env:TONIC_GLOBAL_CACHE_DIR = $cache; $clock = [Diagnostics.Stopwatch]::StartNew()
        $ps = 0..($n - 1) | ForEach-Object { Start-Process "$Tree\tonic.exe" -ArgumentList "c++ -target $target app.cpp -o r$_.exe" -PassThru -NoNewWindow -RedirectStandardError "r$_.log" }
        $ps | ForEach-Object { $null = $_.Handle; $_.WaitForExit() }
        $codes = ($ps | ForEach-Object { $_.ExitCode }) -join ','; $sums = (0..($n - 1) | ForEach-Object { (Get-FileHash "r$_.exe").Hash } | Select-Object -Unique).Count
        $good = ($codes -replace '[0,]', '') -eq '' -and $sums -eq 1
        [IO.File]::AppendAllText($log, "`r`n### $n at once, empty cache, ${target}: exits $codes, distinct programs $sums`r`n$((Get-Content r*.log | Out-String))", $utf8)
        [IO.File]::AppendAllText($table, "$(if ($good) {'ok'} else {'BAD'})  exits $codes  $([int]$clock.Elapsed.TotalSeconds)s  $n at once, empty cache, $target, distinct programs $sums`r`n", $utf8)
        Remove-Item r*.exe, r*.log
    }
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\stop"
    $p = Start-Process "$Tree\tonic.exe" -ArgumentList 'c++ app.cpp -o s.exe' -PassThru -NoNewWindow -RedirectStandardError s.log
    Start-Sleep 4; Stop-Process -Id $p.Id -Force; Start-Sleep 1
    $left = @(Get-Process tonic -ErrorAction SilentlyContinue).Count
    [IO.File]::AppendAllText($table, "note      tonic processes left 1 s after a kill on first use: $left (other parts may be running)`r`n", $utf8)
    T 'after a kill on first use, again' 0 'tonic c++ app.cpp -o s.exe && s.exe' 'hello from C++'
}
'wrong' {
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\cache"
    foreach ($bad in 'sparc-linux','i386-windows-gnu','x86_64-windows-msvc','x86_64-pc-windows-msvc','wasm32-wasi','x86_64-linux-gnu.9.99','windows','nonsense') { T "target $bad" fail "tonic cc -target $bad hello.c -o x" $bad }
    T 'missing file' fail 'tonic cc nothere.c -o x' 'nothere.c'
    T 'missing object' fail 'tonic cc nothere.o -o x' 'nothere.o'
    T 'no input' fail 'tonic cc'
    T 'bad flag' fail 'tonic cc --no-such-flag hello.c -o x' '--no-such-flag'
    T 'MSVC flags' any 'tonic cc /O2 /Fe:x.exe hello.c'
    T 'unknown command' fail 'tonic gcc hello.c'
    T 'command forgotten' fail 'tonic hello.c -o x'
    T 'compile error' fail 'tonic cc broken.c -o x.exe' 'undeclared'
    T 'link error' fail 'tonic cc undefined.c -o x.exe' 'nowhere'
    T 'missing library' fail 'tonic cc hello.c -lnosuch -o x.exe' 'nosuch'
    T 'output folder missing' fail 'tonic cc hello.c -o no\such\folder\x.exe'
    T 'output is a folder' fail 'mkdir adir & tonic cc hello.c -o adir'
    T 'output is a running program' fail 'tonic cc hello.c -o busy.exe && copy /y %SystemRoot%\System32\ping.exe busy.exe >nul && (start /b busy.exe -n 20 127.0.0.1 >nul 2>nul) & tonic cc hello.c -o busy.exe'
    T 'warm the cache' 0 'tonic c++ app.cpp -o xx.exe'
    T 'disk full: cache' fail 'set TONIC_GLOBAL_CACHE_DIR=T:\c&& tonic c++ app.cpp -o x.exe' 'T:\c'
    T 'disk full: fill the rest' any 'for %n in (4000000 1000000 100000 10000 4096) do @for /l %i in (1,1,12) do @fsutil file createnew T:\f%n-%i %n >nul 2>&1 & dir T:\ | find "free"'
    T 'disk full: object' fail 'tonic c++ -c app.cpp -o T:\x.o'
    T 'disk full: program' fail 'tonic c++ app.cpp -o T:\xx.exe'
    T 'disk full: left behind' any 'dir T:\ | find /v "f4" '
    T 'cache without permission' fail 'set TONIC_GLOBAL_CACHE_DIR=C:\locked\c&& tonic cc hello.c -o x.exe' 'C:\locked'
    T 'cache is a file' fail 'echo x > afile & set "TONIC_GLOBAL_CACHE_DIR=%CD%\afile"&& tonic cc hello.c -o x.exe' 'afile'
    T 'output without permission' fail 'tonic cc hello.c -o C:\locked\x.exe' 'locked'
    T 'cache variable empty' any 'mkdir e & cd e && set TONIC_GLOBAL_CACHE_DIR=&& tonic cc ..\hello.c -o x.exe && dir /b'
    T 'tonic copied without lib' any 'mkdir alone & copy "%TREE%\tonic.exe" alone >nul & alone\tonic.exe cc hello.c -o x.exe'.Replace('%TREE%', $Tree)
}
'cmake' {
    $env:TONIC_GLOBAL_CACHE_DIR = "$work\cache"; $env:PATH = "$Tools\cmake\bin;$Tools\ninja;$system"
    Copy-Item -Recurse "$S\proj" proj; Set-Location proj
    $letters = 'my tools ' + [char]0xE9 + ' ' + [char]0x7A7A + ' ' + [char]0x442
    $odd = "C:/Program Files/$letters/" + (Split-Path $Tree -Leaf)
    T 'tools here' any 'cmake --version & ninja --version & where make nmake pkg-config python'
    foreach ($pair in @('plain', $Tree.Replace('\', '/')), @('odd', $odd), @('main', "$($Tree.Replace('\', '/'))/../newer")) {
        $n, $t = $pair
        T "$n native configure" 0 "cmake -B build-$n -G Ninja `"-DCMAKE_TOOLCHAIN_FILE=$t/cmake/tonic.cmake`""
        T "$n native build" 0 "cmake --build build-$n"
        T "$n native test" 0 "ctest --test-dir build-$n --output-on-failure"
        T "$n native install" 0 "cmake --install build-$n --prefix inst-$n --strip && inst-$n\bin\demo.exe" 'greetings cmake 42'
        T "$n tools in the cache" any "findstr /r `"^CMAKE_STRIP ^CMAKE_AR ^CMAKE_RC_COMPILER: ^CMAKE_LINKER`" build-$n\CMakeCache.txt & dir build-$n\demo.exe inst-$n\bin\demo.exe"
    }
    foreach ($target in $all) { T "cmake $target" 0 "cmake -B b-$target -G Ninja `"-DCMAKE_TOOLCHAIN_FILE=$Tree/cmake/tonic.cmake`" -DTONIC_TARGET=$target && cmake --build b-$target && cmake --install b-$target --prefix $($Out.Replace('\', '/'))/out/cmake/$target" }
    T 'back slashes in the toolchain path' any "cmake -B b-back -G Ninja -DCMAKE_TOOLCHAIN_FILE=$Tree\cmake\tonic.cmake && cmake --build b-back"
    T 'without -G Ninja' any "cmake -B b-nog `"-DCMAKE_TOOLCHAIN_FILE=$Tree/cmake/tonic.cmake`""
    T 'nonsense target' fail "cmake -B b-bad -G Ninja `"-DCMAKE_TOOLCHAIN_FILE=$Tree/cmake/tonic.cmake`" -DTONIC_TARGET=nonsense"
}
}
[IO.File]::AppendAllText($table, "finished`r`n", $utf8)
