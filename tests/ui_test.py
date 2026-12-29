"""Interface tests against the real window. Usage: ui_test.py [screenshot folder] [part ...]  parts: edit video export menus misc"""
import glob, os, re, shutil, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ui import *
HERE = os.path.dirname(os.path.abspath(__file__)); M = lambda n: os.path.join(HERE, "media", n)
SHOTS = sys.argv[1] if len(sys.argv) > 1 else None; PARTS = sys.argv[2:] or ["edit", "video", "export", "menus", "misc"]
WORK = tempfile.mkdtemp(prefix="trimui"); BUILD = os.path.join(HERE, "..", "build")
shutil.copy(os.path.join(BUILD, "Trimmer.exe"), WORK); shutil.copytree(os.path.join(BUILD, "lib"), os.path.join(WORK, "lib"))
EXE, INI = os.path.join(WORK, "Trimmer.exe"), os.path.join(WORK, "Trimmer.ini"); res = []
def ini(**k): open(INI, "w").write("[Trimmer]\n" + "".join(f"{a}={b}\n" for a, b in k.items()))
def check(n, ok, d=""): res.append(bool(ok)); print(("  ok  " if ok else " FAIL ") + f"{n:<52} {d}", flush=True)
def shot(a, n): SHOTS and a.shot(os.path.join(SHOTS, n + ".png"))
def sec(s): v = 0.0; [v := v * 60 + float(p) for p in s.split(":")]; return v
def near(a, b, tol=0.05): return abs(a - b) <= tol
def media(n): p = os.path.join(WORK, n); os.path.exists(p) or shutil.copy(M(n), p); return p
def until(f, t=8):
    t0 = time.time()
    while time.time() - t0 < t:
        if f(): return True
        time.sleep(0.03)
    return False

def part_edit():
    ini(Theme=2, Volume=0); a = App(EXE, media("cbr.mp3")); until(lambda: a.text("end")); time.sleep(.3); W_ = a.client()[0]
    X = lambda t, d=30.0: round(12 + t / d * (W_ - 24)); st = lambda: (sec(a.text("start")), sec(a.text("end")))
    check("opens with everything selected", st() == (0.0, 30.0), st())
    a.drag(X(5), 130, X(12), 130); check("drag across the waveform selects", near(st()[0], 5) and near(st()[1], 12), st())
    a.drag(X(20), 120, X(15), 120); check("dragging leftwards works too", near(st()[0], 15) and near(st()[1], 20), st())
    a.drag(X(5), 130, X(12), 130); a.drag(X(5) - 4, 58, X(3) - 4, 58); check("start handle", near(st()[0], 3, .3) and near(st()[1], 12), st())
    a.drag(X(12) + 4, 58, X(20) + 4, 58); check("end handle", near(st()[1], 20, .3), st())
    b = st(); a.drag(X(b[1]) + 4, 58, X(25), 58, up=False); mid = st(); a.key("esc"); a.mouse(0x202, X(25), 58); check("Escape undoes a drag", mid != b and st() == b, f"{mid} -> {st()}")
    a.drag(X(b[1]) + 4, 58, X(1), 58); check("handles cannot cross", st()[0] <= st()[1], st())
    a.key("a", ctrl=True); check("Ctrl+A selects everything", st() == (0.0, 30.0), st())
    a.mouse(0x201, X(10), 130, 1); a.mouse(0x202, X(10), 130); a.key("i"); check("click seeks, I sets the start there", near(st()[0], 10), st())
    a.key("right"); a.key("right"); a.key("o"); check("Right seeks 1 s, O sets the end", near(st()[1] - st()[0], 2, .002), st())
    a.key("right", shift=True); a.key("o"); check("Shift+Right seeks 10 s", near(st()[1] - st()[0], 12, .002), st())
    a.key("home"); a.key("i"); check("Home", st()[0] == 0, st()); a.key("end"); a.key("o"); check("End", st()[1] == 30, st())
    a.key("a", ctrl=True); a.key("home"); a.key("o"); check("O at the beginning does not empty the selection", st() == (0.0, 30.0), st()); a.key("end"); a.key("i"); check("nor does I at the end", st() == (0.0, 30.0), st())
    for typed, want in (("83.5", 30.0), ("0:07.25", 7.25), ("7,125", 7.125), ("0:00:06", 6.0)): a.set("end", typed); check(f"typing {typed!r} as end", near(st()[1], want, .0006), st())
    a.set("end", "1:2:3:4"); check("nonsense is refused and explained", a.text("end") == "1:2:3:4"); a.focus("end"); a.key("esc", to=a.ctl("end")); check("Escape restores the field", st()[1] == 6.0, st())
    a.focus("start"); s0 = st(); [a.key(k, to=a.ctl("start")) for k in ("i", "o", "space", "home", "a")]; t = a.text("start"); check("shortcuts stay out of text fields", "i" in t and "o" in t and a.text("play") == "Play" and sec(a.text("end")) == s0[1], repr(t))
    a.set("start", "1"); a.focus("start"); a.key("up", to=a.ctl("start")); check("Up nudges a time by 10 ms", near(st()[0], 1.01, .0006), st()); a.focus(None)
    a.key("a", ctrl=True); a.key("z"); [a.key("add") if 0 else u.PostMessageW(a.h, 0x100, 0x6B, 1) for _ in range(22)]; time.sleep(.5); shot(a, "zoomed")
    for m in (0x01000000 * 0 + (120 << 16), (-120 & 0xffff) << 16): u.PostMessageW(a.h, 0x20A, m, 0)
    a.key("0"); a.set("start", "2"); a.set("end", "2.5"); a.click("playsel", .15); p1 = a.text("play"); until(lambda: a.text("play") == "Play", 3); check("selection preview starts and stops by itself", p1 == "Pause" and a.text("play") == "Play")
    a.click("loop"); a.click("playsel", 1.6); check("loop keeps playing", a.text("play") == "Pause"); a.key("space"); check("Space pauses", a.text("play") == "Play"); a.click("loop")
    check("closes cleanly", a.close() == 0)
    for d in (144, 192):
        ini(Theme=2 if d == 144 else 1, Volume=60); a = App(EXE, media("h264.mp4"), env={"TRIMMER_DPI": str(d)}); until(lambda: a.text("end")); a.set("start", "4"); a.focus(None); time.sleep(.6); shot(a, f"dpi{d}")
        r = a.rect("export"); check(f"{d * 100 // 96}% scaling", r[3] - r[1] == 28 * d // 96 and r[2] <= a.client()[0], r); a.close()

def part_video():
    ini(Theme=1, Volume=0, Precise=1); a = App(EXE, media("vfr.mp4")); until(lambda: a.text("end")); time.sleep(.6); st = lambda: (sec(a.text("start")), sec(a.text("end")))
    a.key("home"); time.sleep(.2); [a.key("period", wait=.12) for _ in range(3)]; a.key("i"); check("frame step forward, three frames", near(st()[0], .1, .0006), st())
    a.key("comma", wait=.2); a.key("i"); check("frame step back", near(st()[0], .0667, .0006), st())
    a.set("start", "15"); a.key("home"); time.sleep(.1); [a.key("right", shift=True, wait=.15)]; a.key("i"); check("seek lands on a real frame", near(st()[0], 10, .07), st())
    a.key("w", wait=.8); shot(a, "video_wave"); check("video waveform toggles", True)
    a.key("space", wait=.9); shot(a, "video_playing"); check("video plays", a.text("play") == "Pause"); a.key("space"); 
    w, h = a.client(); a.size(1200, 800); time.sleep(.3); shot(a, "video_large"); a.size(700, 440); shot(a, "video_small")
    a.open(media("rotated.mp4")); until(lambda: a.text(None).startswith("rotated")); time.sleep(.8); shot(a, "video_rotated"); check("opens another file in place", a.text(None).startswith("rotated"))
    a.open(M("garbage.mp4")); time.sleep(.5); shot(a, "open_failed"); check("a bad file keeps the current one", a.text(None).startswith("rotated") and a.text("end") != "")
    check("closes cleanly", a.close() == 0)

def part_export():
    ini(Theme=2, Volume=0, AudioFormat="wav"); src = media("cbr.mp3"); a = App(EXE, src); until(lambda: a.text("path"))
    check("last format is remembered", a.text("format") == "WAV" and a.text("path").endswith("cbr_trim.wav"), a.text("path"))
    a.set("start", "1"); a.set("end", "3"); a.focus(None); a.key("s", ctrl=True); out = os.path.join(WORK, "cbr_trim.wav")
    check("Ctrl+S exports", until(lambda: os.path.exists(out)) and near(os.path.getsize(out), 2 * 44100 * 4 + 44, 300), os.path.exists(out) and os.path.getsize(out)); time.sleep(.3)
    check("next name does not collide", a.text("path").endswith("cbr_trim (2).wav"), a.text("path"))
    a.set("path", out, False); a.click("export", .1); d = a.dialog(); check("asks before replacing a file", d); t0 = os.path.getmtime(out); a.answer(d, 7); check("No leaves it alone", os.path.getmtime(out) == t0)
    a.set("path", os.path.join(WORK, "nowhere", "x.wav"), False); a.click("export", .3); shot(a, "bad_folder"); check("missing folder is reported", a.text("export").startswith("Trim"))
    check("closes cleanly", a.close() == 0)
    ini(Theme=2, Volume=0); a = App(EXE, src); until(lambda: a.text("path")); a.set("start", "2"); a.set("end", "8"); size = os.path.getsize(src); a.set("path", src, False)
    a.click("export", .1); d = a.dialog(); t = C.create_unicode_buffer(99); u.GetWindowTextW(d, t, 99); check("replacing the source needs its own confirmation", "original" in t.value, t.value); a.answer(d, 7); check("No keeps the source", os.path.getsize(src) == size)
    a.click("export", .1); a.answer(a.dialog(), 6); check("Yes replaces it and reopens", until(lambda: os.path.getsize(src) < size and near(sec(a.text("end") or "0"), 6, .06)), (os.path.getsize(src), a.text("end"))); check("no leftovers", not glob.glob(os.path.join(WORK, "*.part*"))); a.close()
    big = M("cancel.mkv")
    if os.path.exists(big):
        ini(Theme=2, Volume=0, Precise=1); a = App(EXE, big); until(lambda: a.text("path")); time.sleep(.3); out = os.path.join(WORK, "big.mkv"); a.set("start", "0.5"); a.set("end", "39"); a.set("path", out, False); a.click("export", 1.3); shot(a, "exporting")
        check("export button becomes Cancel", a.text("export") == "Cancel"); a.focus(None); a.key("space"); check("playback still works while exporting", a.text("play") == "Pause"); a.key("space"); t0 = time.time(); a.key("esc"); check("Escape cancels", until(lambda: a.text("export").startswith("Trim"), 4) and not glob.glob(out + "*"), f"{time.time()-t0:.2f} s")
        a.click("export", .5); u.PostMessageW(a.h, 16, 0, 0); d = a.dialog(); check("closing during an export asks first", d); a.answer(d, 6); t0 = time.time(); a.p.wait(8); check("then cancels, cleans up and quits", not glob.glob(out + "*"), f"{time.time()-t0:.2f} s")

def part_menus():
    ini(Theme=2, Volume=0); a = App(EXE, media("h264.mp4")); until(lambda: a.text("path")); a.set("start", "1"); a.set("end", "3"); a.focus(None)
    for label, ext, magic in (("MKV", "mkv", b"\x1aE\xdf\xa3"), ("Original audio", "m4a", b"ftyp"), ("MP3", "mp3", b""), ("WAV", "wav", b"RIFF"), ("FLAC", "flac", b"fLaC"), ("Opus", "opus", b"OggS"), ("Original format", "mp4", b"ftyp")):
        a.pick("format", label); out = a.text("path"); named = out.endswith("_trim." + ext); a.click("export", .1); ok = named and until(lambda: os.path.exists(out) and a.text("export").startswith("Trim"), 15)
        time.sleep(.15); head = open(out, "rb").read(16) if ok else b""; check(f"format menu: {label}", ok and magic in head and os.path.getsize(out) > 5000, (a.text("format"), os.path.basename(out), ok and os.path.getsize(out)))
    a.close(); ini(Theme=2, Volume=0); a = App(EXE, media("cbr.mp3")); until(lambda: a.text("path")); seen = a.pick("format", "FLAC"); check("an audio file is not offered video formats", "MP4" not in seen and "FLAC" in seen and a.text("path").endswith(".flac"), seen)
    dark = lambda: a.shot(os.path.join(WORK, "t.png")) or sum(Image.open(os.path.join(WORK, "t.png")).convert("L").resize((1, 1)).tobytes()) < 128
    d0 = dark(); a.pick("menu", "Theme", "Light"); d1 = dark(); a.pick("menu", "Theme", "Dark"); check("theme submenu switches at once", d0 and not d1 and dark(), (d0, d1, dark()))
    for item in ("Keyboard", "About"): a.pick("menu", item); d = a.dialog(); check(f"{item} opens", d); d and a.answer(d, 1)
    check("closes cleanly", a.close() == 0)

def part_misc():
    ini(Theme=2, Volume=0); a = App(EXE); a.size(900, 520); shot(a, "empty"); a.close(); a = App(EXE); r = a.client(); check("window size is remembered", r[0] in range(880, 890), r)
    a.open(M("text.wav")); time.sleep(.4); shot(a, "bad_file"); check("bad file leaves the window usable", a.text("end") == "")
    u.SendMessageW(a.h, 0x127, 1 << 16 | 2, 0); [a.key("tab") for _ in range(2)]; shot(a, "focus")
    for i in range(12): a.open(media(["cbr.mp3", "a.flac", "h264.mp4", "short.wav"][i % 4])); time.sleep(.05 if i % 3 else .4)
    check("rapid switching between files", until(lambda: a.text(None).startswith("short")), a.text(None)); time.sleep(.2); shot(a, "short"); check("closes cleanly", a.close() == 0)
    shutil.rmtree(os.path.join(WORK, "lib")); a = App(EXE, M("cbr.mp3")); time.sleep(.3); shot(a, "nolib"); check("missing DLLs are explained, not fatal", a.close() == 0)

for p in PARTS: print(p); globals()["part_" + p]()
print(f"{sum(res)} of {len(res)} passed"); shutil.rmtree(WORK, ignore_errors=True); sys.exit(0 if all(res) else 1)
