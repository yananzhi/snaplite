"""Windows startup probe. The tested process signals a unique named event once ready."""
import argparse
import csv
import ctypes
from ctypes import wintypes as wt
from datetime import datetime
import math
from pathlib import Path
import re
import subprocess
import sys
import time
import uuid

if sys.platform != "win32":
    raise SystemExit("This probe uses Windows named events.")

kernel = ctypes.WinDLL("kernel32", use_last_error=True)


def api(name, result, *args):
    fn = getattr(kernel, name)
    fn.argtypes = list(args)
    fn.restype = result
    return fn


create_event = api("CreateEventW", wt.HANDLE, wt.LPVOID, wt.BOOL, wt.BOOL, wt.LPCWSTR)
open_event = api("OpenEventW", wt.HANDLE, wt.DWORD, wt.BOOL, wt.LPCWSTR)
set_event = api("SetEvent", wt.BOOL, wt.HANDLE)
wait = api("WaitForSingleObject", wt.DWORD, wt.HANDLE, wt.DWORD)
close = api("CloseHandle", wt.BOOL, wt.HANDLE)


def simulate(name):
    h = open_event(2, False, name)
    if not h:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if not set_event(h):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        close(h)


def desktop():
    """Do not attribute a locked screen or a changed layout to the app."""
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.OpenInputDesktop.restype = wt.HANDLE
    user.CloseDesktop.argtypes = [wt.HANDLE]
    handle = user.OpenInputDesktop(0, False, 1)
    if not handle:
        raise RuntimeError("no accessible input desktop")
    user.CloseDesktop(handle)
    user.WindowFromPoint.argtypes = [wt.POINT]
    user.WindowFromPoint.restype = wt.HWND
    user.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
    name = ctypes.create_unicode_buffer(128)
    user.GetClassNameW(user.WindowFromPoint(wt.POINT(0, 0)), name, len(name))
    wts = ctypes.WinDLL("wtsapi32")
    data, length = wt.LPVOID(), wt.DWORD()
    if not wts.WTSQuerySessionInformationW(None, -1, 25, ctypes.byref(data), ctypes.byref(length)):
        raise RuntimeError("cannot verify WTS session state")
    try:
        # Windows x64 WTSINFOEXW, level 1. The 8-byte-aligned union starts at
        # offset 8, followed by SessionId, SessionState and SessionFlags.
        if length.value < 20 or wt.DWORD.from_address(data.value).value != 1:
            raise RuntimeError("unknown WTS session information")
        if (wt.DWORD.from_address(data.value + 12).value != 0 or
                wt.DWORD.from_address(data.value + 16).value != 1 or
                name.value == "LockScreenBackstopFrame"):
            raise RuntimeError("session locked or disconnected; no desktop timing recorded")
    finally:
        wts.WTSFreeMemory(data)
    return tuple(user.GetSystemMetrics(n) for n in (80, 76, 77, 78, 79))


def measure(command, timeout, timings=None):
    name = "Local\\LightSnapProbe_" + uuid.uuid4().hex
    h = create_event(None, True, False, name)
    if not h:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        argv = command + ["--probe-ready=" + name]
        start = time.perf_counter_ns()
        child = subprocess.Popen(argv, stderr=subprocess.PIPE)
        try:
            code = wait(h, int(timeout * 1000))
            elapsed = (time.perf_counter_ns() - start) / 1e6
            if code != 0:
                raise RuntimeError(f"no ready signal (wait={code}, child={child.poll()})")
            _, diagnostics = child.communicate(timeout=timeout)
            if child.returncode:
                raise RuntimeError(f"child exit code {child.returncode}")
            if timings is not None:
                match = re.search(rb"capture=([\d.]+) paint=([\d.]+) ready=([\d.]+) ms", diagnostics)
                if match:
                    timings[:] = [float(x) for x in match.groups()]
            return elapsed
        finally:
            # Only the freshly launched test child may be stopped on a timeout.
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=3)
            child.stderr.close()
    finally:
        close(h)


def percentile(samples, fraction):
    return sorted(samples)[math.ceil(len(samples) * fraction) - 1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, help="SnapLite.exe implementing --probe-ready")
    parser.add_argument("--runs", type=int, default=30)
    parser.add_argument("--monitors", type=int, help="require this many active monitors")
    parser.add_argument("--warmup", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=5)
    parser.add_argument("--out", type=Path, help="New CSV file, never overwritten")
    parser.add_argument("--self-test", action="store_true", help="Check the protocol using Python only")
    parser.add_argument("--probe-ready", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.probe_ready:
        if not args.probe_ready.startswith("Local\\LightSnapProbe_"):
            parser.error("unexpected event prefix")
        simulate(args.probe_ready)
        return
    if args.runs < 1 or args.warmup < 0 or not (0.1 <= args.timeout <= 60):
        parser.error("runs >= 1, warmup >= 0, timeout 0.1..60")
    if args.self_test:
        cmd = [sys.executable, "-B", str(Path(__file__).resolve())]
        print("SELF-TEST only. These are Python process timings, not Windows screenshot app results.")
    elif args.exe and args.exe.is_file():
        cmd = [str(args.exe.resolve())]
    else:
        parser.error("pass an existing built --exe path or use --self-test")
    if args.out and args.out.exists():
        parser.error("choose a new --out filename")
    if not args.self_test:
        ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    layout = ("",)*5 if args.self_test else desktop()
    if args.monitors is not None and layout[0] != args.monitors:
        parser.error(f"expected {args.monitors} monitors, found {layout[0]}")
    samples = []
    rows = []
    for k in range(args.warmup + args.runs):
        stamp = datetime.now().astimezone().isoformat(timespec="seconds")
        warm = k < args.warmup
        phases = [""]*3
        row = [stamp, "warmup" if warm else "measured", k + 1]
        try:
            value = measure(cmd, args.timeout, phases)
            if not args.self_test and desktop() != layout:
                raise RuntimeError("desktop layout changed during measurement")
        except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
            rows.append([*row, "", *phases, *layout, str(error)])
            break
        rows.append([*row, round(value, 3), *phases, *layout, ""])
        if not warm:
            samples.append(value)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with args.out.open("x", newline="", encoding="utf-8-sig") as file:
            writer = csv.writer(file)
            writer.writerow(["time", "phase", "iteration", "ready_ms", "capture_ms", "paint_ms",
                             "composite_ms", "monitors", "left", "top", "width", "height", "failure"])
            writer.writerows(rows)
    if rows[-1][-1]:
        raise RuntimeError(f"iteration {len(rows)} failed: {rows[-1][-1]}")
    print(f"n={len(samples)} p50={percentile(samples,.5):.2f} p95={percentile(samples,.95):.2f} max={max(samples):.2f} ms")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)
