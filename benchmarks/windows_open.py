"""Windows open-to-visible benchmark for standalone Markdown editors.

Only benchmark-created processes and Markdown files are touched. Window probes
read DWM-composited desktop pixels and never send input to an editor.
"""

import argparse
import csv
import ctypes as C
from ctypes import wintypes as W
import hashlib
import json
from pathlib import Path
import re
from shutil import copyfile
import subprocess
import time


MiB = 1024 * 1024
MARKERS = ("MMMMMMMMMMMMMMM ZORT BENCH", "111111111111111 ZORT BENCH")
COMMON = "\n\n### 小程序\n\n中文段落 with **bold** and `inline code`.\n\n```\nconst sample = 123;\n```\n\n"
USER = C.WinDLL("user32", use_last_error=True)
GDI = C.WinDLL("gdi32", use_last_error=True)
KERNEL = C.WinDLL("kernel32", use_last_error=True)
PSAPI = C.WinDLL("psapi", use_last_error=True)


def api(dll, name, result, *args):
    method = getattr(dll, name)
    method.restype = result
    method.argtypes = args
    return method


H = W.HANDLE
P = C.c_void_p
WINDOW_PROC = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
enum_windows = api(USER, "EnumWindows", W.BOOL, WINDOW_PROC, W.LPARAM)
visible = api(USER, "IsWindowVisible", W.BOOL, W.HWND)
get_title = api(USER, "GetWindowTextW", C.c_int, W.HWND, W.LPWSTR, C.c_int)
get_rect = api(USER, "GetWindowRect", W.BOOL, W.HWND, P)
window_pid = api(USER, "GetWindowThreadProcessId", W.DWORD, W.HWND, P)
window_at = api(USER, "WindowFromPoint", W.HWND, W.POINT)
root_window = api(USER, "GetAncestor", W.HWND, W.HWND, W.UINT)
get_dc = api(USER, "GetDC", H, W.HWND)
release_dc = api(USER, "ReleaseDC", C.c_int, W.HWND, H)
create_dc = api(GDI, "CreateCompatibleDC", H, H)
delete_dc = api(GDI, "DeleteDC", W.BOOL, H)
delete_object = api(GDI, "DeleteObject", W.BOOL, H)
select_object = api(GDI, "SelectObject", H, H, H)
create_dib = api(GDI, "CreateDIBSection", H, H, P, W.UINT, P, H, W.DWORD)
bitblt = api(GDI, "BitBlt", W.BOOL, H, C.c_int, C.c_int, C.c_int, C.c_int,
             H, C.c_int, C.c_int, W.DWORD)
flush_gdi = api(GDI, "GdiFlush", W.BOOL)
create_job = api(KERNEL, "CreateJobObjectW", H, P, W.LPCWSTR)
assign_job = api(KERNEL, "AssignProcessToJobObject", W.BOOL, H, H)
terminate_job = api(KERNEL, "TerminateJobObject", W.BOOL, H, W.UINT)
query_job = api(KERNEL, "QueryInformationJobObject", W.BOOL, H, C.c_int, P, W.DWORD, P)
close_handle = api(KERNEL, "CloseHandle", W.BOOL, H)
open_process = api(KERNEL, "OpenProcess", H, W.DWORD, W.BOOL, W.DWORD)
process_memory = api(PSAPI, "GetProcessMemoryInfo", W.BOOL, H, P, W.DWORD)


class Memory(C.Structure):
    _fields_ = [("size", W.DWORD), ("faults", W.DWORD)] + [(name, C.c_size_t) for name in (
        "peak_working", "working", "peak_paged", "paged", "peak_nonpaged", "nonpaged",
        "pagefile", "peak_pagefile", "private")]


class Bitmap(C.Structure):
    _fields_ = [("size", W.DWORD), ("width", W.LONG), ("height", W.LONG),
                ("planes", W.WORD), ("bits", W.WORD), ("compression", W.DWORD),
                ("image_size", W.DWORD), ("x", W.LONG), ("y", W.LONG),
                ("used", W.DWORD), ("important", W.DWORD)]


class Incomplete(Exception):
    pass


def prefix(marker):
    return (("# " + marker + "\n\n") * 3).encode("utf-8")


def fixture(root, name, target, block, marker=0):
    path = root / (name + ".md")
    content = prefix(MARKERS[marker])
    if not block:
        content += COMMON.encode("utf-8")
    if target:
        if block:
            content += b"```\n"
            part = b"const sampleValue = benchmarkCounter + 123;\n"
            close = b"```\n"
        else:
            part = COMMON.encode("utf-8")
            close = b""
        content += part * ((target - len(content) - len(close)) // len(part)) + close
    path.write_bytes(content)
    return path, len(content), hashlib.sha256(content).hexdigest()


class Job:
    def __init__(self, app, args):
        self.handle = create_job(None, None)
        if not self.handle:
            raise C.WinError(C.get_last_error())
        try:
            self.process = subprocess.Popen([str(app), *map(str, args)], cwd=app.parent,
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError:
            close_handle(self.handle)
            raise
        if not assign_job(self.handle, int(self.process._handle)):
            error = C.get_last_error()
            self.process.kill()
            self.process.wait()
            close_handle(self.handle)
            raise C.WinError(error)

    def pids(self):
        # JOBOBJECT_BASIC_PROCESS_ID_LIST starts with two DWORD counts.
        data = C.create_string_buffer(8 + C.sizeof(C.c_size_t) * 128)
        if not query_job(self.handle, 3, data, len(data), None):
            raise C.WinError(C.get_last_error())
        count = W.DWORD.from_buffer(data, 4).value
        return set((C.c_size_t * count).from_buffer(data, 8))

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        try:
            terminate_job(self.handle, 0)
            self.process.wait(timeout=5)
        finally:
            close_handle(self.handle)


def find_window(pids, file):
    matches = []
    stem = re.compile(r"(?<![\w-])" + re.escape(file.stem) + r"(?![\w-])", re.IGNORECASE)

    @WINDOW_PROC
    def visit(window, _):
        if not visible(window):
            return True
        pid = W.DWORD()
        window_pid(window, C.byref(pid))
        if pid.value in pids:
            title = C.create_unicode_buffer(1024)
            get_title(window, title, len(title))
            if file.name.casefold() in title.value.casefold() or stem.search(title.value):
                matches.append(window)
        return True

    enum_windows(visit, 0)
    return matches[0] if len(matches) == 1 else None


class Probe:
    def __init__(self):
        self.screen = get_dc(None)
        self.memory = create_dc(self.screen)
        self.bitmap = None
        self.previous = None
        self.pointer = C.c_void_p()
        self.shape = None

    def resize(self, width, height):
        self.drop_bitmap()
        bitmap = Bitmap(C.sizeof(Bitmap), width, -height, 1, 32)
        self.bitmap = create_dib(self.screen, C.byref(bitmap), 0, C.byref(self.pointer), None, 0)
        if not self.bitmap:
            raise C.WinError(C.get_last_error())
        self.previous = select_object(self.memory, self.bitmap)
        self.shape = width, height

    def drop_bitmap(self):
        if self.bitmap:
            select_object(self.memory, self.previous)
            delete_object(self.bitmap)
            self.bitmap = None

    def sample(self, window):
        rect = W.RECT()
        if not get_rect(window, C.byref(rect)):
            return None
        full_width = rect.right - rect.left
        full_height = rect.bottom - rect.top
        # Top content region. Include enough of the center for different gutters.
        x = rect.left + int(full_width * .18)
        y = rect.top + 105
        width = int(full_width * .64)
        height = min(320, full_height - 155)
        if width < 200 or height < 120:
            return None
        for px in (x + 2, x + width // 2, x + width - 3):
            for py in (y + 2, y + height // 2, y + height - 3):
                hit = window_at(W.POINT(px, py))
                if not hit or root_window(hit, 2) != window:
                    return None
        if self.shape != (width, height):
            self.resize(width, height)
        if not bitblt(self.memory, 0, 0, width, height, self.screen, x, y, 0x00CC0020 | 0x40000000):
            return None
        flush_gdi()
        return (width, height), C.string_at(self.pointer, width * height * 4)

    def close(self):
        self.drop_bitmap()
        delete_dc(self.memory)
        release_dc(None, self.screen)


def dark(pixel, at):
    return pixel[at] + pixel[at + 1] + pixel[at + 2] < 435


def fingerprint(reference, control):
    if not reference or not control or reference[0][0] != control[0][0]:
        raise Incomplete("calibration views have different window sizes")
    shape = reference[0][0]
    frames = reference + control
    if any(frame[0] != shape for frame in frames):
        raise Incomplete("window size changed during calibration")
    samples = ([], [])
    for at in range(0, len(frames[0][1]), 8):
        target = dark(reference[0][1], at)
        if all(dark(frame[1], at) == target for frame in reference[1:]) and all(
                dark(frame[1], at) != target for frame in control):
            samples[int(target)].append(at)
    count = min(384, len(samples[0]), len(samples[1]))
    if count < 60:
        raise Incomplete("could not find enough stable contrasting marker pixels")
    checks = [(group[i * len(group) // count], bool(value))
              for value, group in enumerate(samples) for i in range(count)]
    return shape, checks


def match_score(frame, signature):
    if not frame or frame[0] != signature[0]:
        return None
    hit = sum(dark(frame[1], offset) == expected for offset, expected in signature[1])
    return hit / len(signature[1])


def private_mib(pids):
    if not pids:
        return None
    total = 0
    for pid in pids:
        handle = open_process(0x1000, False, pid)
        if not handle:
            return None
        stats = Memory()
        stats.size = C.sizeof(stats)
        ok = process_memory(handle, C.byref(stats), stats.size)
        close_handle(handle)
        if not ok:
            return None
        total += stats.private
    return round(total / MiB, 1)


def observe(probe, app, launch_args, file, timeout, signature=None):
    start = time.perf_counter()
    title_at = frame_at = None
    window = None
    images = []
    samples = 0
    first_sample = last_sample = best = None
    with Job(app, launch_args) as job:
        while time.perf_counter() - start < timeout:
            if not window:
                pids = job.pids()
                if not pids:
                    break
                window = find_window(pids, file)
                if window:
                    title_at = time.perf_counter()
            if window:
                if signature:
                    score = match_score(probe.sample(window), signature)
                    if score is not None:
                        last_sample = time.perf_counter()
                        first_sample = first_sample or last_sample
                        samples += 1
                        best = max(best or 0, score)
                        if score >= .90:
                            frame_at = last_sample
                            break
                elif time.perf_counter() - title_at > 1:
                    if frame := probe.sample(window):
                        images.append(frame)
                    if len(images) == 4:
                        return images
            time.sleep(.012 if signature else .05)

        if not signature:
            phase = "foreground pixels unavailable" if title_at else "no matching window in the benchmark job"
            raise Incomplete(f"calibration failed ({file.name}): {phase}")
        memory = None
        if frame_at:
            time.sleep(1)
            memory = private_mib(job.pids())
        if frame_at:
            status = "visible"
        elif samples:
            status = "marker_unconfirmed"
        elif title_at:
            status = "pixels_unavailable"
        else:
            status = "no_owned_window"
        return {
            "status": status,
            "title_ms": round((title_at - start) * 1000, 1) if title_at else None,
            "visible_ms": round((frame_at - start) * 1000, 1) if frame_at else None,
            "private_mib_after_one_sec": memory,
            "probe_frames": samples,
            "first_probe_ms": round((first_sample - start) * 1000, 1) if first_sample else None,
            "last_probe_ms": round((last_sample - start) * 1000, 1) if last_sample else None,
            "best_marker_fraction": round(best, 4) if best is not None else None,
            "early_exit": job.process.poll(),
        }


def obsidian_arguments(root, file, args):
    """Restore one synthetic note in a dedicated vault and desktop profile."""
    profile = root / "obsidian-profile"
    vault = root / "vaults" / file.stem
    vault_settings = vault / ".obsidian"
    profile.mkdir(parents=True, exist_ok=True)
    vault_settings.mkdir(parents=True, exist_ok=True)
    note = vault / file.name
    if not note.exists() or file.stat().st_mtime_ns > note.stat().st_mtime_ns:
        copyfile(file, note)

    leaf = "0000000000000003"
    note_view = {
        "type": "markdown",
        "state": {"file": file.name, "mode": "source", "source": False},
        "icon": "lucide-file",
        "title": file.stem,
    }
    tabs = {"id": "0000000000000002", "type": "tabs", "children": [{"id": leaf, "type": "leaf", "state": note_view}]}
    workspace = {
        "main": {"id": "0000000000000001", "type": "split", "children": [tabs], "direction": "vertical"},
        "left": {"id": "0000000000000004", "type": "split", "children": [], "direction": "horizontal",
                 "width": 280, "collapsed": True},
        "right": {"id": "0000000000000005", "type": "split", "children": [], "direction": "horizontal",
                  "width": 280, "collapsed": True},
        "left-ribbon": {"hiddenItems": {}},
        "active": leaf,
        "lastOpenFiles": [file.name],
    }
    key = hashlib.sha256(str(vault).encode("utf-8")).hexdigest()[:16]
    configs = ((profile / "obsidian.json", {"vaults": {key: {"path": str(vault), "ts": 1, "open": True}}}),
               (vault_settings / "workspace.json", workspace),
               (vault_settings / "app.json", {"defaultViewMode": "source", "livePreview": True}))
    for path, config in configs:
        path.write_text(json.dumps(config), encoding="utf-8")
    return [f"--user-data-dir={profile}", *args]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--app-args", default="[]", help="JSON array of app flags placed before the file path")
    parser.add_argument("--scratch", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--obsidian-live-preview", action="store_true", help="restore a synthetic single-note vault")
    parser.add_argument("--cases", default="mixed-1,mixed-10,code-10,code-100")
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=15)
    options = parser.parse_args()
    api(USER, "SetProcessDpiAwarenessContext", W.BOOL, P)(P(-4))
    app = options.app.resolve(strict=True)
    args = json.loads(options.app_args)
    if not isinstance(args, list) or not all(isinstance(item, str) for item in args):
        parser.error("--app-args must be a JSON array of strings")
    cases = []
    for case in options.cases.split(','):
        style, separator, size = case.partition('-')
        if not separator or style not in ('mixed', 'code') or not size.isascii() or not size.isdigit() or int(size) < 1:
            parser.error(f"invalid case: {case}")
        cases.append((case, style, int(size)))
    if options.trials < 1 or options.timeout < 2:
        parser.error("--trials must be positive and --timeout must be at least two seconds")
    root = options.scratch.resolve()
    root.mkdir(parents=True, exist_ok=True)
    probe = Probe()

    def launch(file, signature=None):
        launch_args = obsidian_arguments(root, file, args) if options.obsidian_live_preview else [*args, file]
        return observe(probe, app, launch_args, file, options.timeout, signature)

    try:
        a, _, _ = fixture(root, "calibration-A", 0, False)
        b, _, _ = fixture(root, "calibration-B", 0, False, 1)
        reference = launch(a)
        control = launch(b)
        signature = fingerprint(reference, control)
        repeat_score = match_score(launch(a)[-1], signature)
        if repeat_score is None or repeat_score < .90:
            raise Incomplete("an independent repeat did not reproduce the reference marker")
        print(f"{app.name}: calibrated {len(signature[1])} marker pixels", flush=True)
        options.output.parent.mkdir(parents=True, exist_ok=True)
        with options.output.open("w", encoding="utf-8", newline="") as destination:
            writer = None
            for name, style, size in cases:
                file, length, sha = fixture(root, name, size * MiB, style == "code")
                for trial in range(1, options.trials + 1):
                    result = {"case": name, "trial": trial, "bytes": length, "sha256": sha,
                              **launch(file, signature)}
                    if not writer:
                        writer = csv.DictWriter(destination, result.keys())
                        writer.writeheader()
                    writer.writerow(result)
                    destination.flush()
                    print(result, flush=True)
    finally:
        probe.close()


if __name__ == "__main__":
    try:
        main()
    except Incomplete as error:
        raise SystemExit(str(error)) from None
