"""Measures the real application. Usage: perf.py [startup] [memory] [long]"""
import sys, time, statistics; sys.path.insert(0, "tests"); from ui import *
k, ps = C.windll.kernel32, C.windll.psapi
k.GetCurrentProcess.restype = W.HANDLE; k.OpenProcess.restype = W.HANDLE; k.GetProcessTimes.argtypes = (W.HANDLE,) + (C.c_void_p,) * 4
class PMC(C.Structure): _fields_ = [("cb", W.DWORD), ("pf", W.DWORD)] + [(n, C.c_size_t) for n in "pws ws a b c d page ppage priv".split()]
ps.GetProcessMemoryInfo.argtypes = (W.HANDLE, C.c_void_p, W.DWORD)
def mem(a): c = PMC(); c.cb = C.sizeof(c); ps.GetProcessMemoryInfo(int(a.p._handle), C.byref(c), c.cb); return c.priv / 2**20, c.ws / 2**20
def cpu(a): t = [C.c_ulonglong() for _ in range(4)]; k.GetProcessTimes(int(a.p._handle), *map(C.byref, t)); return (t[2].value + t[3].value) / 1e4
def load(a, s): c, t = cpu(a), time.perf_counter(); time.sleep(s); return (cpu(a) - c) / ((time.perf_counter() - t) * 10)
def ini(**kw): open("build/Trimmer.ini", "w").write("[Trimmer]\n" + "".join(f"{a}={b}\n" for a, b in kw.items()))
def row(n, a, s=2): p, w = mem(a); print(f"{n:<44} private {p:6.1f} MB   working set {w:6.1f} MB   cpu {load(a, s):5.2f}% of one core", flush=True)
EXE = "build/Trimmer.exe"; what = sys.argv[1:] or ["startup", "memory", "long"]
def go(*f, settle=1.0): a = App(EXE, *f); time.sleep(settle); return a
if "startup" in what:
    ini(); ts = []; fs = []
    for i in range(15):
        a = App(EXE); u.SendMessageW(a.h, 0, 0, 0); ts.append((time.perf_counter() - a.t0) * 1e3 - 50); a.close()   # minus the helper's own 50 ms sleep
    for f in ("cbr.mp3", "h264.mp4"):
        r = []
        for i in range(8):
            a = App(EXE, "tests/media/" + f)
            while not a.text("end"): time.sleep(.001)
            r.append((time.perf_counter() - a.t0) * 1e3); a.close()
        fs.append(f"{f} {statistics.median(r):.0f} ms")
    print(f"startup to a painted, responsive window: median {statistics.median(ts):.0f} ms, first {ts[0]:.0f}, max {max(ts):.0f}; launched with a file, until editable: {', '.join(fs)}")
if "memory" in what:
    ini(Theme=2, Volume=0); a = go(); row("idle, no file", a); a.close()
    a = go("tests/media/cbr.mp3", settle=2); row("30 s MP3 open, waveform done", a); a.click("play", .5); row("  playing", a); a.click("play", 4); row("  paused for 4 s", a, 3); a.close()
    a = go("tests/media/h264.mp4", settle=2); row("small H.264 open", a); a.click("play", .5); row("  playing", a); a.click("play", 1); row("  paused", a); a.close()
    a = go("tests/media/big1080p.mp4", settle=2); row("20 min 1080p H.264 (2 GB) open", a); a.click("play", .5); row("  playing, hardware decoding", a, 3); a.click("play", 1); row("  paused", a); a.close()
if "long" in what:
    ini(Theme=2, Volume=0)
    for f in ("long3h.mp3", "long10h_vbr.mp3", "long1h.flac", "long3h.mp4"):
        t0 = time.perf_counter(); a = App(EXE, "tests/media/" + f)
        while not a.text("end"): time.sleep(.002)
        t1 = time.perf_counter(); worst = 0
        if f.endswith("mp4"): a.click("wave", 0)
        # the interface must keep answering while the waveform is read
        c = cpu(a); t = time.perf_counter(); idle = 0
        while time.perf_counter() - t < 60 and idle < 5:
            s = time.perf_counter(); u.SendMessageW(a.h, 0, 0, 0); worst = max(worst, time.perf_counter() - s); time.sleep(.05); n = cpu(a); idle = idle + 1 if n - c < 4 else 0; c = n
        el = time.perf_counter() - t - .25; s = time.perf_counter(); a.key("end", wait=0); a.key("left", shift=True, wait=0); u.SendMessageW(a.h, 0, 0, 0); a.click("play", .6)
        p, w = mem(a); print(f"{f:<18} opens in {(t1-t0)*1e3:5.0f} ms, waveform in {el:5.1f} s, slowest UI response meanwhile {worst*1e3:4.1f} ms, private {p:.1f} MB, at {a.text("start")}, plays near the end: {a.text('play') == 'Pause'}, {a.text('end')}", flush=True); a.close()
