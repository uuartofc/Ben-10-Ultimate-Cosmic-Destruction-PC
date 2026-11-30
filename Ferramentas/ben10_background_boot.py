
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time
import uuid
import wave

class SecurityAttributes(c.Structure):
    _fields_ = [("size", w.DWORD), ("descriptor", w.LPVOID), ("inherit", w.BOOL)]

class StartupInfo(c.Structure):
    _fields_ = [
        ("size", w.DWORD), ("reserved", w.LPWSTR), ("desktop", w.LPWSTR),
        ("title", w.LPWSTR), ("x", w.DWORD), ("y", w.DWORD), ("width", w.DWORD),
        ("height", w.DWORD), ("char_width", w.DWORD), ("char_height", w.DWORD),
        ("fill", w.DWORD), ("flags", w.DWORD), ("show", w.WORD),
        ("reserved_size", w.WORD), ("reserved_data", w.LPVOID), ("stdin", w.HANDLE),
        ("stdout", w.HANDLE), ("stderr", w.HANDLE),
    ]

class ProcessInfo(c.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]

kernel = c.WinDLL("kernel32", use_last_error=True)
user = c.WinDLL("user32", use_last_error=True)
user.CreateDesktopW.argtypes = (w.LPCWSTR, w.LPCWSTR, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID)
user.CreateDesktopW.restype = w.HANDLE
user.CloseDesktop.argtypes = (w.HANDLE,)
kernel.CreateFileW.argtypes = (w.LPCWSTR, w.DWORD, w.DWORD, c.POINTER(SecurityAttributes),
                               w.DWORD, w.DWORD, w.HANDLE)
kernel.CreateFileW.restype = w.HANDLE
kernel.CreateProcessW.argtypes = (w.LPCWSTR, w.LPWSTR, w.LPVOID, w.LPVOID, w.BOOL,
                                  w.DWORD, w.LPVOID, w.LPCWSTR,
                                  c.POINTER(StartupInfo), c.POINTER(ProcessInfo))
kernel.CreateProcessW.restype = w.BOOL
kernel.CloseHandle.argtypes = (w.HANDLE,)
kernel.WaitForSingleObject.argtypes = (w.HANDLE, w.DWORD)
kernel.WaitForSingleObject.restype = w.DWORD
kernel.TerminateProcess.argtypes = (w.HANDLE, w.UINT)
kernel.GetExitCodeProcess.argtypes = (w.HANDLE, c.POINTER(w.DWORD))
kernel.GetProcessTimes.argtypes = (w.HANDLE,) + (c.POINTER(w.FILETIME),) * 4
kernel.GetProcessTimes.restype = w.BOOL

def process_cpu_seconds(handle):
    created, exited, kernel_time, user_time = (w.FILETIME() for _ in range(4))
    if not kernel.GetProcessTimes(handle, c.byref(created), c.byref(exited),
                                  c.byref(kernel_time), c.byref(user_time)):
        return None
    ticks = sum((t.dwHighDateTime << 32) | t.dwLowDateTime for t in (kernel_time, user_time))
    return round(ticks / 10_000_000, 3)

def create_file(path, access, disposition):
    attributes = SecurityAttributes(c.sizeof(SecurityAttributes), None, True)
    handle = kernel.CreateFileW(str(path), access, 3, c.byref(attributes), disposition, 0x80, None)
    if handle == w.HANDLE(-1).value:
        raise c.WinError(c.get_last_error())
    return handle

def run(args):
    output = args.output.resolve()
    output.mkdir(parents=True)
    for guest in ("hdd0", "hdd1", "frames"):
        (output / guest).mkdir()
    env = os.environ.copy()
    env.pop("BEN10_SKIP_INTRO", None)
    if args.skip_intro:
        env["BEN10_SKIP_INTRO"] = "1"
    env.pop("PS3_NO_AUDIO", None)
    env.update({
        "PS3_VFS_ROOT": str(args.disc),
        "PS3_HDD0_ROOT": str(output / "hdd0"),
        "PS3_HDD1_ROOT": str(output / "hdd1"),
        "PS3_DEV_FLASH": str(args.project / "Jogar" / "firmware"),
        "PS3_TITLE": "Ben 10 background boot test",
        "BEN10_JQ_EXPERIMENTAL": "1",
        "SPURS_TASKATTR_DESC": "1",
        "PS3_MUTE": "1",
        "AUDIO_RATE": "1",
        "CELLMARK_DUMP": os.environ.get("BEN10_TEST_CAPTURES", "22"),
        "CELLMARK_DUMP_DIR": str(output / "frames"),
        "CELLMARK_DUMP_EVERY": os.environ.get("BEN10_TEST_CAPTURE_EVERY", "120"),
    })
    if args.pad_file:
        env["PAD_FILE"] = str(args.pad_file.resolve())
    if env["CELLMARK_DUMP"] == "0":
        env.pop("CELLMARK_DUMP")
    env_block = c.create_unicode_buffer("\0".join(f"{k}={v}" for k, v in sorted(env.items(), key=lambda kv: kv[0].casefold())) + "\0\0")
    name = "Ben10Codex_" + uuid.uuid4().hex[:12]
    desktop = user.CreateDesktopW(name, None, None, 0, 0x10000000, None)
    if not desktop:
        raise c.WinError(c.get_last_error())
    handles = []
    proc = ProcessInfo()
    try:
        handles.append(create_file("NUL", 0x80000000, 3))
        handles.append(create_file(output / "stdout.log", 0x40000000, 2))
        handles.append(create_file(output / "stderr.log", 0x40000000, 2))
        startup = StartupInfo()
        startup.size = c.sizeof(startup)
        startup.desktop = name
        startup.flags = 0x100
        startup.stdin, startup.stdout, startup.stderr = handles
        command = c.create_unicode_buffer(subprocess.list2cmdline((str(args.exe), str(args.project / "EBOOT.elf"))))
        start = time.monotonic()
        if not kernel.CreateProcessW(str(args.exe), command, None, None, True, 0x08004400,
                                     c.cast(env_block, w.LPVOID), str(output), c.byref(startup), c.byref(proc)):
            raise c.WinError(c.get_last_error())
        print(f"candidate_pid={proc.pid} timeout_s={args.seconds} output={output}", flush=True)
        wait = kernel.WaitForSingleObject(proc.process, args.seconds * 1000)
        if wait == 0xFFFFFFFF:
            raise c.WinError(c.get_last_error())
        timed_out = wait == 0x102
        if timed_out:
            kernel.TerminateProcess(proc.process, 124)
            kernel.WaitForSingleObject(proc.process, 5000)
        status = w.DWORD()
        if not kernel.GetExitCodeProcess(proc.process, c.byref(status)):
            raise c.WinError(c.get_last_error())
        result = {"pid": proc.pid, "timeout": timed_out, "exit": status.value,
                  "seconds": round(time.monotonic() - start, 2),
                  "cpu_seconds": process_cpu_seconds(proc.process)}
        (output / "status.json").write_text(json.dumps(result), encoding="utf-8")
        print(json.dumps(result), flush=True)
    finally:
        if proc.thread:
            kernel.CloseHandle(proc.thread)
        if proc.process:
            kernel.CloseHandle(proc.process)
        for handle in handles:
            kernel.CloseHandle(handle)
        user.CloseDesktop(desktop)

parser = argparse.ArgumentParser()
parser.add_argument("--project", required=True, type=Path)
parser.add_argument("--disc", required=True, type=Path)
parser.add_argument("--exe", required=True, type=Path)
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--seconds", type=int, default=45)
parser.add_argument("--pad-file", type=Path)
parser.add_argument("--skip-intro", action="store_true")
args = parser.parse_args()
if not 1 <= args.seconds <= 420:
    parser.error("seconds must be between 1 and 420")
run(args)
