#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

abilists=$install/lib/libc/glibc/abilists
cp "$abilists" "$scratch/abilists.original"

cache_stubs_dir() {
    found=$(find "$1/o" -type f -name libc.so.6 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-glibc-stubs: no cached libc.so.6 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-glibc-stubs: multiple cached libc.so.6 files under $1/o: $found" >&2
        exit 1
    fi
    dirname "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" libc.so.6)" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" libc.so.6)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" libc.so.6)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" libc.so.6)" 1 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-glibc-stubs: warm link changed the program bytes" >&2
    exit 1
fi
stubs1=$(cache_stubs_dir "$cache1")
if [ "$(basename "$(dirname "$stubs1")")" != o ]; then
    echo "cache-glibc-stubs: cached stubs not under o/<digest>/: $stubs1" >&2
    exit 1
fi
count1=$(find "$stubs1" -type f | wc -l | tr -d ' ')
if [ "$count1" -ne 8 ]; then
    echo "cache-glibc-stubs: expected 8 stub libraries, found $count1 in $stubs1" >&2
    ls -la "$stubs1" >&2
    exit 1
fi
for name in libc.so.6 libld.so.2 libm.so.6 libresolv.so.2 libpthread.so.0 libdl.so.2 librt.so.1 libutil.so.1; do
    if [ ! -f "$stubs1/$name" ]; then
        echo "cache-glibc-stubs: missing $name in $stubs1" >&2
        exit 1
    fi
done
echo "case 1: cold build 1, warm hit 0 builds, identical program bytes"

# 2. Every target and glibc version links; cached stub bytes equal the reference.
python3 - "$tonic" "$hello_source" "$scratch" <<'PY'
import hashlib
import os
import subprocess
import sys

tonic, hello, scratch = sys.argv[1:4]

expected = {
    "x86_64-linux-gnu.2.28": {
        "libc.so.6": "6fa5ee13348ed7020ffdb5d755d1ecb1ac9d286a18099a6b5c9ed68656490c90",
        "libdl.so.2": "62771caa99096fcb841a079b76b19bb2b33c65daf9af4f18eb3c1740819dea37",
        "libld.so.2": "d7839532519d85e8432f62bde2feab675b0a2cdf3c5653468f8e1a313931e2c0",
        "libm.so.6": "97e6c62bedfaf5552e96f8dec705e8dccc6434f9b83527a49d1b69d0a0a8cd5e",
        "libpthread.so.0": "d9d962ecb3f2cdd6d872f38a74d1d28ecab3cb5a03a96519914f8b112a7d1e8f",
        "libresolv.so.2": "7ea426be92bdfc769bd4f4aeb173fec2f9259e4a82693216f5805e10e8973321",
        "librt.so.1": "8ec0cab440226dd0498b7685f130f4e0a83c5bc45040e18027055bddcca93378",
        "libutil.so.1": "fd001a65fbe5bd10aeea6d5fe8f907ccecf7380cfa715d18c636979703e7ebcd",
    },
    "x86_64-linux-gnu": {
        "libc.so.6": "17be3dbd12a3edfc38cff855df023732d2cf0d1bac1a13f22d693389dca72efb",
        "libdl.so.2": "5bf95c5c04e876fa400951b5fc64160fbf88d6c3e8284b0c94d67cf0cf7cf8b1",
        "libld.so.2": "260f2503e55c02995e48d31b2dc1cc322acffcbce66213d3e656402cbaa26e03",
        "libm.so.6": "24eb1c89d7d2946cbf8305205b6570b7eff840ae8747550c55a30e7613d0c581",
        "libpthread.so.0": "30cf17b4424b4de204da55d929a1c3248add46c92690d392077c851ca83cbb2c",
        "libresolv.so.2": "64ca2b386d4a5e1640fda7120dda045faef3cfb24f735ea4df3823a5943cb53a",
        "librt.so.1": "2404fcc263083287cf874cee830fff0bea50ccb012db3a2b92e5ae73989ea72c",
        "libutil.so.1": "1393df55ac09b419e36988c54a68212335604d03a35798b31ec8e9e37161ec55",
    },
    "x86_64-linux-gnu.2.33": {
        "libc.so.6": "d82f6a86abe38b0dda26cb27872bcd2dafed3cc98223243bdf0f1e4e1e3c2380",
        "libdl.so.2": "e557ddba5ab81832117b069f548fb3d1bb415c9c61af125b73e277c4ab2d4622",
        "libld.so.2": "db7935d2c4e2b978b13e5124a4dbf657f3b0ead1f69bf11947e5a365e70306e6",
        "libm.so.6": "0aff3fcf27482cc0c4c59b7a3eb22ec7b57142a9cb83120be1aee63074b5d7e6",
        "libpthread.so.0": "518d0c163c5a3bdcb5e4bc471342161376bf310d2d1e40df8eeb3975d8716ab6",
        "libresolv.so.2": "82c1be304737fa04a4350bcc1f697e89353548bbe63878ec6e950539522e25b0",
        "librt.so.1": "a4d142f21f21105b98c0c34c69e00f0975d4ec6ea83fb185498583da66d6b9fc",
        "libutil.so.1": "ef0ced8b3dd2f4d4d82cfbe261c09d485282eda225f490844c4f1db0cccb6590",
    },
    "x86_64-linux-gnu.2.34": {
        "libc.so.6": "fa4a4a1cffdac623579bafb748814a06b9d3641be15e4f13cdd80bbea7a6e7be",
        "libld.so.2": "39e04eaac650442bb92b0b582dab59140f52a661533a1f5d03590b868e4ecb6d",
        "libm.so.6": "5389f0e33ca9b63adb4a5ba989fd7cf8c815cb84be444cbcfeff71caff5159fd",
        "libresolv.so.2": "5ba3e9718820757b5299a5247de9cb028495e7739505d088aef806be3585dba7",
    },
    "x86_64-linux-gnu.2.38": {
        "libc.so.6": "096f8d886703434267487d23a38247ce0bed27553165b93df1249893050f7745",
        "libld.so.2": "13ac20b8f19710d3a1087aa334c6c81efe82be8cdefa6e32afa2180bebd84ebb",
        "libm.so.6": "57d981589d0e021ac29ad09651392adf24fe73c90109f23984001d335d202033",
        "libresolv.so.2": "92abb44b300e2a40376cf34fdacd4ac0aa6a8b053108c7cdc2381b93a1bfdc0e",
    },
    "aarch64-linux-gnu.2.28": {
        "libc.so.6": "9e95026431f991bd9d6bd711f3549d9a0aef6bb783339b95ec064cc1d2f80ab3",
        "libdl.so.2": "03b52a0456945603767bf19b3c154e79c6ef3ebce5bb263f39d60f3daf7162a4",
        "libld.so.2": "2f429633c246317b32fbc0fee07052978de9cfcc2cbad643bcee54aaf93a8a09",
        "libm.so.6": "f2f6043499283107731cdb3ccd426cf183f0358e5eee1a4aa8893488243ed33b",
        "libpthread.so.0": "56049e33681527b036b315a6bd3ce368a45e4a2f87c6309692e830f19e4a2d75",
        "libresolv.so.2": "e70b5eed0545ff8cbfa6da359dad6bd4c6beb62efcb064914b8e0da00044ae16",
        "librt.so.1": "2ea4fcd85af4e1fb08a1719725bdf299943accf8ffa1e78f25d82206f2018a5f",
        "libutil.so.1": "df43f06a2ec375552ed5f83b0fddf83614dc3ff4c81497daaec3d7da4ce42d78",
    },
    "aarch64-linux-gnu": {
        "libc.so.6": "73a2f19cd93a7cbd0e11b6de41210066dadbb268a6162611a81503599cdc3813",
        "libdl.so.2": "73206aa602f3744b4798ac3c75a3e8c036cb8047910b48c49ad0ec0f94f86b97",
        "libld.so.2": "e483871f7eeb96ea8eb464924a54f1696f993aff80ea29ba30da6d7599317249",
        "libm.so.6": "1126e25d0908a34ab1a623eac3c8e8c9f9656d8d04f4d9da640fc28b0904e72a",
        "libpthread.so.0": "2e50d909485dcb651885c703af8f1b4e1f000fc349009f5bd3454fadacde10d2",
        "libresolv.so.2": "5b1348f1e392d4b2ea871a93622f548066ba9fc216a0165ace4937a4b9be6292",
        "librt.so.1": "81c67411d879f64d220fa19bfb40a0fceb6453b430cef6d834c9ebf15ff34567",
        "libutil.so.1": "49fb8f25420a61de4c90bd6990ce9d6ee0023fde90d78b03c339eaa8944739db",
    },
    "aarch64-linux-gnu.2.33": {
        "libc.so.6": "0acf0f63d342ff3a1b62759369b2510cf3992c2c1c71293c41201aa7d52ffec1",
        "libdl.so.2": "c172abaf40c3584325811dbaf2bba712896ebf7be30863fa30a27674f4775010",
        "libld.so.2": "e8949e76a7c68af7bd2ba776de1cccb0f11c629498534b1b815779096abf7af4",
        "libm.so.6": "71ee5ecca09c8f941d426d22cb2b6c71572367b6d9204cd0de8c37182c5a830c",
        "libpthread.so.0": "ac60daac664b5a80b76ad7954b0f148d59eca394dd638daf3c4a6f90569dd69a",
        "libresolv.so.2": "4ad49d60ebca53b9046d418b43a328441b0e400f789ed901fe492df4e9b5aed9",
        "librt.so.1": "820dfb5917c9ef94b8e84ee28243b2109dead23c95d5487b6a94b32e4fa7b628",
        "libutil.so.1": "a185137aa82bc3fda0984ecfc4efd8ba9be3a1ea7355b08d1dd984ec5a50ed36",
    },
    "aarch64-linux-gnu.2.34": {
        "libc.so.6": "f93907e87426daf468595a74a6006949b8e997dceca7cb1d4a019e3bb76bc89c",
        "libld.so.2": "0c5c2d0ced70c209ca9eaf72eb11966d598606b39f2b24c6461bbd776186cc5c",
        "libm.so.6": "e7ca45b56c554f2092faaabdc65c08db0092f200ed663110a8c9bd8ed8eda448",
        "libresolv.so.2": "c664d1e0410f80f989a3c9c4c556b817b5dfdbe84ae9217f2f7d468f5d277427",
    },
    "aarch64-linux-gnu.2.38": {
        "libc.so.6": "6246fca24b1bad0826578ae449c75c58ec71a7476d96c6f6a243c1d486e1bb37",
        "libld.so.2": "47c350030beb4699cdfea033ea4998e2822e489c4f0570e130c4ca85a1824235",
        "libm.so.6": "257f7b4d5c53d9e01e983a121d4aba64c65ac5498a8198ce1d5321fc2326cdd9",
        "libresolv.so.2": "2cb02d2324a1c5f8087ba6e8974ce7f4445e745854bf0aa348fb6bc36de4e7a8",
    },
}

def sha256(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()

for target, files in expected.items():
    cache = os.path.join(scratch, "matrix-" + target)
    env = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=cache, TONIC_CACHE_TRACE="1")
    output = os.path.join(scratch, "hello-" + target)
    proc = subprocess.run([tonic, "cc", "-target", target, hello, "-o", output],
                          capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        raise AssertionError("link failed for %s: %s" % (target, proc.stderr))
    trace = proc.stderr.splitlines()
    builds = []
    hits = []
    for line in trace:
        words = line.split()
        if len(words) < 3:
            continue
        if words[1] == "build" and os.path.isfile(os.path.join(words[2], "libc.so.6")):
            builds.append(line)
        if words[1] == "hit" and os.path.isfile(os.path.join(words[2], "libc.so.6")):
            hits.append(line)
    if len(builds) != 1 or hits:
        raise AssertionError("trace for %s: expected 1 build and 0 hits: %s" % (target, proc.stderr))
    directories = []
    for root, _, names in os.walk(os.path.join(cache, "o")):
        if "libc.so.6" in names:
            directories.append(root)
    if len(directories) != 1:
        raise AssertionError("expected one stub output directory for %s, got %r" % (target, directories))
    directory = directories[0]
    actual = {name: sha256(os.path.join(directory, name)) for name in os.listdir(directory)}
    if actual != files:
        raise AssertionError("stub library hashes differ for %s:\n cache %r\n reference %r" %
                             (target, sorted(actual.items()), sorted(files.items())))
print("case 2: %d target/version links equal the reference stub libraries" % len(expected))
PY

# 3. An abilists edit rebuilds the entry once; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" libc.so.6)" 1 build "$scratch/c3-first.trace"
first3_hash=$(digest "$out/hello3")
printf '\ncache-glibc-stubs abilists change\n' >>"$abilists"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3" 2>"$scratch/c3-abilists.trace"
expect_count "case 3 abilists rebuild builds" "$(count_builds_of "$scratch/c3-abilists.trace" libc.so.6)" 1 build "$scratch/c3-abilists.trace"
expect_count "case 3 abilists rebuild hits" "$(count_hits_of "$scratch/c3-abilists.trace" libc.so.6)" 0 hit "$scratch/c3-abilists.trace"
if [ "$(digest "$out/hello3")" != "$first3_hash" ]; then
    echo "cache-glibc-stubs: abilists edit changed the program bytes" >&2
    exit 1
fi
entries=$(find "$cache3/o" -type f -name libc.so.6 | wc -l | tr -d ' ')
if [ "$entries" -ne 2 ]; then
    echo "cache-glibc-stubs: expected 2 stub cache entries after one abilists edit, got $entries" >&2
    exit 1
fi
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" libc.so.6)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" libc.so.6)" 1 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/hello3-moved")" != "$first3_hash" ]; then
    echo "cache-glibc-stubs: moved install changed the program bytes" >&2
    exit 1
fi
cp "$scratch/abilists.original" "$abilists"
echo "case 3: abilists edit rebuilt once, moved install hit"

# 4. Four simultaneous cold links build once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-glibc-stubs: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index")" != "$first_hash" ]; then
        echo "cache-glibc-stubs: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" libc.so.6)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" libc.so.6)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-glibc-stubs: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built $(cache_stubs_dir "$cache4") once"

# 5. Commands that never link succeed with an unusable cache root.
check_lazy_commands x86_64-linux-gnu "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-linux-gnu "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside the cached glibc stubs.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
cd "$out7"
"$tonic" cc -target aarch64-windows-gnu -O2 "$programs/hello.c" -o hello-aarch64.exe
"$tonic" cc -target x86_64-macos -O2 "$programs/hello.c" -o hello-x86_64-macos
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
echo "case 7: windows and macos links succeeded"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-glibc-stubs.sh" "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: test and stage-pieces syntax ok"
echo "cache-glibc-stubs: PASS"
