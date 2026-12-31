#!/usr/bin/env python3
import os
import sys
import time
from pathlib import Path

WAIT_SECONDS = 600


def holders(tree, destination):
    import ctypes
    from ctypes import wintypes

    class Status(ctypes.Structure):
        _fields_ = [("status", ctypes.c_void_p), ("information", ctypes.c_void_p)]

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    query_file = ctypes.WinDLL("ntdll").NtQueryInformationFile
    query_file.restype = ctypes.c_uint32
    query_file.argtypes = [wintypes.HANDLE, ctypes.POINTER(Status), wintypes.LPVOID, wintypes.ULONG, ctypes.c_int]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD,
                                   wintypes.DWORD, wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.K32EnumProcesses.argtypes = [ctypes.POINTER(wintypes.DWORD), wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
                                                  ctypes.POINTER(wintypes.DWORD)]
    read_attributes, share_all, open_existing, folders_too, limited_query = 0x80, 7, 3, 0x02000000, 0x1000
    process_ids_using_file = 47

    def image(process):
        handle = kernel.OpenProcess(limited_query, False, process)
        if not handle:
            return None
        path, size = ctypes.create_unicode_buffer(32768), wintypes.DWORD(32768)
        found = kernel.QueryFullProcessImageNameW(handle, 0, path, ctypes.byref(size))
        kernel.CloseHandle(handle)
        return path.value if found else None

    def users(path):
        handle = kernel.CreateFileW(str(path), read_attributes, share_all, None, open_existing, folders_too, None)
        if handle == wintypes.HANDLE(-1).value:
            return [(None, f"a process that stops it opening ({ctypes.WinError(ctypes.get_last_error())})")]
        found = (ctypes.c_size_t * 1024)()
        status = query_file(handle, ctypes.byref(Status()), found, ctypes.sizeof(found), process_ids_using_file)
        kernel.CloseHandle(handle)
        if status:
            return [(None, f"a process Windows does not list (status {status:#x})")]
        count = ctypes.cast(found, ctypes.POINTER(wintypes.ULONG))[0]
        return [(image(process), f"process {process}") for process in found[1:count + 1] if process != os.getpid()]

    def running():
        ids, size = (wintypes.DWORD * 16384)(), wintypes.DWORD()
        kernel.K32EnumProcesses(ids, ctypes.sizeof(ids), ctypes.byref(size))
        return [image(process) for process in ids[:size.value // ctypes.sizeof(wintypes.DWORD)]]

    def contents(folder):
        yield folder
        if not os.path.isdir(folder):
            return
        for entry in sorted(os.scandir(folder), key=lambda entry: entry.is_dir()):
            if entry.is_dir():
                yield from contents(entry.path)
            else:
                yield entry.path

    # Scripts run beside each other. A tonic of another script's folder cannot be what this one left running.
    tonics = [name for name in running() if name and is_within(name, tree.parent)]
    return [(path, *user) for place in (tree, destination) if place.exists()
            for path in contents(str(place)) for user in users(path)], tonics


def is_within(name, folder):
    path = Path(name)
    return folder in path.parents or path.resolve().is_relative_to(folder.resolve())


def is_ours(name, tree):
    return Path(name).name.lower().startswith("tonic") or is_within(name, tree)


def refuse(reason, error, tree, destination):
    try:
        os.replace(tree, destination)
        again = "a second move worked"
    except OSError as failure:
        again = f"a second move failed: {failure}"
    raise SystemExit(f"move: {reason}: {error}; {again}")


def main():
    tree, destination = Path(sys.argv[1]).absolute(), Path(sys.argv[2]).absolute()
    began, reported, unnamed = time.monotonic(), set(), set()
    while True:
        try:
            os.replace(tree, destination)
            if reported:
                print(f"move: moved after {time.monotonic() - began:.0f} seconds", flush=True)
            return
        except OSError as failure:
            if os.name != "nt" or failure.winerror not in (5, 32):
                raise
            error = failure
        started = time.monotonic()
        found, tonics = holders(tree, destination)
        looked = f"after looking for {time.monotonic() - started:.3f} seconds"
        for path, name, description in found:
            # A program that ends during the look has no name, and holds nothing at the next one.
            if name is None and (path, description) not in unnamed:
                unnamed.add((path, description))
                continue
            if name is None or is_ours(name, tree):
                refuse(f"{path} is held by {name or description} {looked}", error, tree, destination)
            if (path, name) not in reported:
                print(f"move: waiting for {name}, which holds {path}", flush=True)
                reported.add((path, name))
        if tonics:
            refuse(f"{tree} cannot move while {', '.join(tonics)} runs, {looked}", error, tree, destination)
        if not found and not reported:
            refuse(f"nothing seen holding {tree} {looked}", error, tree, destination)
        if time.monotonic() - began > WAIT_SECONDS:
            raise SystemExit(f"move: still held after {WAIT_SECONDS} seconds: {error}")
        time.sleep(0.05)


if __name__ == "__main__":
    main()
