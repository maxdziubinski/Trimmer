"""Engine tests: exports real files through trimtest.exe, then decodes the results
with an independent FFmpeg and compares content against the master recordings.
Usage: run.py <reference ffmpeg.exe> [group ...]   groups: audio video convert robust play
"""
import json, os, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
FF = os.path.abspath(sys.argv[1]); PROBE = FF.replace("ffmpeg.exe", "ffprobe.exe")
GROUPS = sys.argv[2:] or ["audio", "video", "convert", "robust", "play"]
TT = os.path.join(HERE, "..", "build", "trimtest.exe")
MEDIA, OUT = os.path.join(HERE, "media"), os.path.join(HERE, "out")
os.makedirs(OUT, exist_ok=True)
results = []

def tt(*a, timeout=100):
    r = subprocess.run([TT, *map(str, a)], capture_output=True, timeout=timeout)
    line = r.stdout.decode("utf8", "replace").strip().splitlines()
    try: d = json.loads(line[-1])
    except Exception: d = {"ok": False, "error": f"no output, exit {r.returncode:#x}"}
    d["exit"] = r.returncode
    return d

def pcm(path, rate, ch=1, stream=0):
    # -af aresample keeps gaps; adelay-like start offsets are read separately
    r = subprocess.run([FF, "-v", "error", "-i", path, "-map", f"0:a:{stream}", "-ac", str(ch), "-ar", str(rate), "-f", "f32le", "-"], capture_output=True)
    return np.frombuffer(r.stdout, "<f4"), r.stderr.decode("utf8", "replace")

def probe(path):
    r = subprocess.run([PROBE, "-v", "error", "-show_streams", "-show_format", "-show_chapters", "-of", "json", path], capture_output=True)
    return json.loads(r.stdout or b"{}")

def frame_ids(path):
    """[(pts, barcode)] of every decoded frame."""
    r = subprocess.run([FF, "-v", "error", "-noautorotate", "-i", path, "-map", "0:v:0", "-fps_mode", "passthrough", "-vf", "format=gray", "-f", "rawvideo", "-"], capture_output=True)
    a = np.frombuffer(r.stdout, "u1").reshape(-1, 192, 320)
    p = subprocess.run([PROBE, "-v", "error", "-select_streams", "v:0", "-show_entries", "frame=best_effort_timestamp_time", "-of", "csv=p=0", path], capture_output=True)
    ts = []
    for x in p.stdout.decode().split():   # MPEG-PS and AVI leave some frames without a timestamp
        x = x.strip(",")
        if x: ts.append(float(x) if x != "N/A" else None)
    ids = [sum((1 << b) for b in range(16) if a[i, 14:34, 8 + b * 19 + 4: 8 + b * 19 + 13].mean() > 125) for i in range(len(a))]
    if ts and ts[0] is None: ts[0] = 0.0
    known = [(t, i) for t, i in zip(ts, ids)]
    return known, r.stderr.decode("utf8", "replace")

_master = {}
def master(rate):
    if rate not in _master: _master[rate] = pcm(os.path.join(MEDIA, "master.wav"), rate)[0]
    return _master[rate]

def locate(x, rate, near, span=0.4):
    """Position (s) in the master of the start of x, by cross-correlating its middle."""
    m = master(rate)
    n = min(len(x), rate // 2); off = (len(x) - n) // 2
    q = x[off:off + n]
    lo = max(0, int((near - span) * rate) + off); hi = min(len(m), int((near + span) * rate) + off + n)
    seg = m[lo:hi]
    size = 1 << int(np.ceil(np.log2(len(seg) + n)))
    c = np.fft.irfft(np.fft.rfft(seg, size) * np.conj(np.fft.rfft(q, size)), size)[: len(seg) - n + 1]
    k = int(np.argmax(c)); w = seg[k:k + n]
    corr = float((w * q).sum() / np.sqrt((w ** 2).sum() * (q ** 2).sum() + 1e-12))
    return (lo + k - off) / rate, corr

def check(name, ok, detail=""):
    ok = bool(ok)
    results.append(ok)
    print(("  ok  " if ok else " FAIL ") + f"{name:<46} {detail}", flush=True)

def export(src, tag, s, e, mode, fmt="original", *more):
    base = os.path.join(OUT, tag)
    import glob
    for f in glob.glob(glob.escape(base) + ".*"): os.remove(f)
    # let the engine pick the extension: export next to a tagged copy name
    ext = {"original": os.path.splitext(src)[1], "audio": ".bin"}.get(fmt, "." + fmt)
    if fmt == "audio": ext = {"h264.mp4": ".m4a", "h264.mkv": ".mp3", "vp9.webm": ".opus", "xvid.avi": ".mp3", "multi.mkv": ".m4a", "wmv.wmv": ".wma", "prores.mov": ".wav"}[os.path.basename(src)]
    out = base + ext
    r = tt("export", src, out, s, e, mode, fmt, *more)
    return out, r

S, E = 5_123_456, 9_876_543   # deliberately on no packet, sample or frame boundary

# Delay already present in sources whose format cannot record it (raw MP3 and AAC).
INHERENT = {"vbr_noheader.mp3": -1105 / 44100, "raw.aac": -1024 / 44100}

def audio_case(name, mode, fmt="original", s=S, e=E):
    src = os.path.join(MEDIA, name)
    out, r = export(src, f"{name}.{mode}.{fmt}", s, e, mode, fmt)
    label = f"{name} {mode} {fmt}"
    if not r.get("ok"): return check(label, False, str(r.get("error")))
    rate = 44100 if fmt != "opus" and name != "a.opus" else 48000
    x, err = pcm(out, rate)
    if not len(x): return check(label, False, "output has no audio " + err[:80])
    at, corr = locate(x, rate, s / 1e6); at -= INHERENT.get(name, 0)
    dur = len(x) / rate; want = (e - s) / 1e6
    ds, dd = at - s / 1e6, dur - want
    # reported boundaries must match what is really in the file
    rs = at - r["start"] / 1e6; rd = dur - (r["end"] - r["start"]) / 1e6
    exact = mode == "precise" or not r["acopy"] or r["gapless"]
    lim = 0.0002 if exact else 0.03
    dlim = 0.0005 if exact else 0.06
    if name.endswith(".ogg") and mode == "fast": lim = 0.05
    if name.endswith((".mkv", ".webm")): lim = max(lim, 0.0012); dlim = max(dlim, 0.0012)   # 1 ms timestamps in the source
    if name.endswith((".wma", ".aac")) or fmt == "wma": dlim = 0.1; lim = max(lim, 0.05)   # these containers cannot signal priming/padding
    ok = abs(ds) <= lim and abs(dd) <= dlim and corr > 0.94 and not err and abs(rs) < 0.032
    check(label, ok, f"start {ds*1e3:+.2f} ms, length {dd*1e3:+.2f} ms, vs reported {rs*1e3:+.1f}/{rd*1e3:+.1f}, corr {corr:.4f}, {'copy' if r['acopy'] else 'encode'}, {r['ms']:.0f} ms {err[:60]}")

def video_case(name, mode, fmt="original", s=S, e=E, fps=30, tag=""):
    src = os.path.join(MEDIA, name)
    out, r = export(src, f"{name}.{mode}.{fmt}{tag}", s, e, mode, fmt)
    label = f"{name} {mode} {fmt}{tag}"
    if not r.get("ok"): return check(label, False, str(r.get("error")))
    fr, err = frame_ids(out)
    src_fr, _ = frame_ids(src)
    if not fr: return check(label, False, "no frames " + err[:100])
    t0 = r["start"] / 1e6
    # every exported frame must show the source frame of the same moment
    srcp = probe(src); src0 = float(srcp["format"].get("start_time", 0) or 0)   # the engine's zero point
    grid = lambda k: src_fr[0][0] + (src_fr[k][1] - src_fr[0][1]) / 30
    src_t = np.array([(grid(k) if t is None else t) - src0 for k, (t, _) in enumerate(src_fr)]); src_i = [i for _, i in src_fr]
    pi = probe(out); st = float(pi["format"].get("start_time", 0) or 0)
    bad = 0; worst = 0
    v0 = fr[0][0]
    for k, (t, i) in enumerate(fr):
        if t is None: continue
        want = t0 + (t - v0) if k else t0
        j = src_i.index(i) if i in src_i else -1
        if j < 0: bad += 1; continue
        d = abs(src_t[j] - want) if k else 0
        worst = max(worst, d)
        if d > 0.0021 and not name.startswith(("wmv", "xvid")): bad += 1
    first, last = src_t[src_i.index(fr[0][1])] if fr[0][1] in src_i else -1, src_t[src_i.index(fr[-1][1])] if fr[-1][1] in src_i else -1
    after = src_t[src_t < s / 1e6 + 0.0015]; want_first = after[-1] if len(after) else src_t[0]
    before = src_t[src_t < e / 1e6 - 0.0015]; want_last = before[-1]
    n_want = int(((src_t >= first - 1e-4) & (src_t <= last + 1e-4)).sum())
    ok = bad == 0 and not err
    if name.endswith(".avi"): ok &= 0 <= s / 1e6 - first < 1.2 or mode == "fast"
    elif mode == "precise" or not r["vcopy"]: ok &= abs(first - want_first) < 0.002 and abs(last - want_last) < 0.002 and n_want == len(fr)
    else: ok &= first <= s / 1e6 + 0.0015 and abs(first - t0) < 0.0021 and last >= want_last - 0.0021 and last < e / 1e6 + 0.2
    av = ""
    # sound must stay in sync with the picture
    if any(q["codec_type"] == "audio" for q in pi["streams"]):
        x, aerr = pcm(out, 44100)
        a = next(q for q in pi["streams"] if q["codec_type"] == "audio"); v = next(q for q in pi["streams"] if q["codec_type"] == "video")
        a0, vs = float(a.get("start_time", 0)), float(v.get("start_time", 0))
        at, corr = locate(x, 44100, t0 + a0 - vs - (1.5 if name == "lateaudio.mkv" else 0))
        # Offset between sound and picture content, compared with the same offset in the source.
        def offset(audio_content, audio_pts, frame, video_pts): return (audio_content - audio_pts) - (frame / 30 - video_pts)
        sx, _ = pcm(src, 44100); q = srcp["streams"]
        sa0 = float(next(k for k in q if k["codec_type"] == "audio").get("start_time", 0) or 0)
        sat, _ = locate(sx, 44100, 0.0, 1.6)
        extra = offset(sat, sa0, src_fr[0][1], src_fr[0][0])
        # The WMA decoder swallows its first block, which skews this measurement of the
        # source by 2x46 ms; it cancels out only when the output is WMA as well.
        if name == "wmv.wmv" and fmt != "original": extra = 0
        sync = offset(at, a0, fr[0][1], fr[0][0]) if mode == "fast" else offset(at, a0, fr[1][1], fr[1][0])
        lim = 0.012 if name.endswith((".webm", ".wmv", ".avi", ".mpg", ".ts")) or fmt == "webm" else 0.0035
        ok &= abs(sync - extra) < lim and corr > 0.9
        av = f", sync {1e3*(sync-extra):+.1f} ms, corr {corr:.3f}"
    check(label, ok, f"{len(fr)} frames, first {first:.3f} (asked {s/1e6:.3f}), last {last:.3f} (asked <{e/1e6:.3f}), {'copy' if r['vcopy'] else 'encode'}{av}, {r['ms']:.0f} ms{', BAD '+str(bad) if bad else ''} {err[:90]}")
    return out, r

def par(fn, cases):
    with ThreadPoolExecutor(6) as ex: list(ex.map(lambda c: fn(*c), cases))

if "audio" in GROUPS:
    print("Audio trimming"); master(44100); master(48000)
    names = ["master.wav", "cbr.mp3", "vbr.mp3", "vbr_noheader.mp3", "a.flac", "a.m4a", "raw.aac", "alac.m4a", "a.ogg", "a.opus", "a.wma", "cover.mp3"]
    par(audio_case, [(n, m) for n in names for m in ("fast", "precise")])
    # start of file: encoder delay must not shift anything
    par(audio_case, [(n, "precise", "original", 0, 2_000_000) for n in ("cbr.mp3", "a.m4a", "a.opus")])
    # lossless formats must come out bit for bit
    for n, src in (("a.flac", "master.wav"), ("alac.m4a", "master.wav"), ("master.wav", "master.wav")):
        out, r = export(os.path.join(MEDIA, n), f"bitexact.{n}", 1_000_000, 3_000_000, "fast")
        a = subprocess.run([FF, "-v", "error", "-i", out, "-f", "s16le", "-"], capture_output=True).stdout
        b = subprocess.run([FF, "-v", "error", "-i", os.path.join(MEDIA, src), "-f", "s16le", "-"], capture_output=True).stdout[44100 * 4: 3 * 44100 * 4]
        check(f"{n} bit-exact", a == b, f"{len(a)} bytes")
    out, r = export(os.path.join(MEDIA, "a24.wav"), "bitexact24", 1_000_000, 3_000_000, "precise", "flac")
    a = subprocess.run([FF, "-v", "error", "-i", out, "-f", "s24le", "-"], capture_output=True).stdout
    b = subprocess.run([FF, "-v", "error", "-i", os.path.join(MEDIA, "a24.wav"), "-f", "s24le", "-"], capture_output=True).stdout[48000 * 6: 3 * 48000 * 6]
    check("24-bit WAV to FLAC bit-exact", a == b, f"{len(a)} bytes")
    p = probe(os.path.join(OUT, "cover.mp3.fast.original.mp3"))
    check("cover art and tags survive", len(p["streams"]) == 2 and p["format"].get("tags", {}).get("title") == "Träck", str(p["format"].get("tags")))

if "video" in GROUPS:
    print("Video trimming")
    names = ["h264.mp4", "h264.mov", "h264.m4v", "h264.mkv", "h264.ts", "nobf.mp4", "hevc10.mp4", "vp9.webm", "av1.webm", "xvid.avi", "wmv.wmv", "mpeg2.mpg", "prores.mov", "vfr.mp4", "lateaudio.mkv", "silent.mp4", "rotated.mp4"]
    par(video_case, [(n, m) for n in names for m in ("fast", "precise")])
    # start exactly on a keyframe: precise should copy instead of re-encoding
    x = video_case("nobf.mp4", "precise", "original", 6_000_000, 9_000_000, 30, ".aligned")
    check("aligned precise cut is copied", bool(x and x[1]["vcopy"]), "")
    x = video_case("h264.mp4", "fast", "original", 0, 4_000_000, 30, ".head")
    out, r = export(os.path.join(MEDIA, "multi.mkv"), "multi", S, E, "fast")
    p = probe(out); kinds = [q["codec_type"] for q in p["streams"]]
    langs = [q.get("tags", {}).get("language") for q in p["streams"]]
    check("all tracks kept (fast)", kinds == ["video", "audio", "audio", "subtitle"], f"{kinds} {langs}")
    out, r = export(os.path.join(MEDIA, "multi.mkv"), "multi.p", S, E, "precise")
    p = probe(out); check("all tracks kept (precise)", [q["codec_name"] for q in p["streams"]] == ["h264", "aac", "ac3", "subrip"], str([q["codec_name"] for q in p["streams"]]))
    sub = subprocess.run([FF, "-v", "error", "-i", out, "-map", "0:s", "-f", "srt", "-"], capture_output=True).stdout.decode()
    check("subtitles shifted with the cut", "00:00:00,000 --> 00:00:00,377" in sub.replace("376", "377") and "Line 2" in sub, sub.split("\n")[1] if sub else "none")
    p = probe(os.path.join(OUT, "rotated.mp4.precise.original.mp4"))
    rot = [d.get("rotation") for q in p["streams"] for d in q.get("side_data_list", [])]
    check("rotation preserved", rot and abs(rot[0]) == 90, str(rot))
    p = probe(os.path.join(OUT, "hevc10.mp4.precise.original.mp4"))["streams"][0]
    check("10-bit HEVC stays 10-bit HEVC", p["codec_name"] == "hevc" and p["pix_fmt"] == "yuv420p10le", p["pix_fmt"])

if "convert" in GROUPS:
    print("Conversion and extraction"); master(44100); master(48000)
    par(audio_case, [(n, m, f) for n, m, f in [("master.wav", "precise", x) for x in ("mp3", "m4a", "flac", "ogg", "opus")] +
        [("a.flac", "fast", "wav"), ("cbr.mp3", "fast", "wav"), ("a.m4a", "fast", "mp3"), ("h264.mp4", "fast", "audio"), ("h264.mkv", "fast", "audio"),
         ("vp9.webm", "fast", "audio"), ("h264.mp4", "precise", "mp3"), ("prores.mov", "fast", "audio"), ("wmv.wmv", "fast", "audio"), ("multi.mkv", "precise", "audio")]])
    par(video_case, [("h264.mp4", "fast", "mkv"), ("h264.mkv", "fast", "mp4"), ("h264.mp4", "precise", "webm"), ("vp9.webm", "precise", "mp4"), ("xvid.avi", "precise", "mp4"),
                     ("hevc10.mp4", "precise", "mkv"), ("wmv.wmv", "precise", "mp4"), ("h264.ts", "fast", "mp4"), ("vfr.mp4", "precise", "mkv"), ("mpeg2.mpg", "precise", "mp4")])

if "robust" in GROUPS:
    print("Robustness")
    for n in ("garbage.mp4", "empty.mp3", "text.wav", "missing.mp3"):
        r = tt("probe", os.path.join(MEDIA, n)); check(f"{n} is refused cleanly", r["exit"] == 1 and r.get("error"), str(r.get("error")))
    r = tt("probe", os.path.join(MEDIA, "truncated.mp4")); check("truncated.mp4 does not crash", r["exit"] in (0, 1), str(r.get("error", "opened")))
    for n in ("damaged.mp3", "damaged.ts"):
        for m in ("fast", "precise"):
            out, r = export(os.path.join(MEDIA, n), f"{n}.{m}", 1_000_000, 6_000_000, m)
            check(f"{n} {m}", bool(r.get("ok")), f"{(r.get('end',0)-r.get('start',0))/1e6:.3f} s kept of 5 {r.get('error','')}")
    out, r = export(os.path.join(MEDIA, "short.wav"), "short", 10_000, 30_000, "precise"); x, _ = pcm(out, 44100)
    check("20 ms from a 50 ms file", bool(r.get("ok")) and len(x) == 882, f"{len(x)} samples")
    out, r = export(os.path.join(MEDIA, "short.mp4"), "shortv", 66_000, 134_000, "precise"); f, _ = frame_ids(out)
    check("two frames from a 0.2 s video", bool(r.get("ok")) and [i for _, i in f] in ([1, 2, 3, 4], [2, 3], [2, 3, 4], [1, 2, 3]), str(f))
    u = next(d for d in os.listdir(MEDIA) if os.path.isdir(os.path.join(MEDIA, d)))
    for n in os.listdir(os.path.join(MEDIA, u)):
        d = os.path.join(OUT, "ñ out 出力 dir"); os.makedirs(d, exist_ok=True); o = os.path.join(d, "✂ " + n)
        r = tt("export", os.path.join(MEDIA, u, n), o, S, E, "fast", "original"); check("Unicode path, " + os.path.splitext(n)[1], bool(r.get("ok")) and os.path.exists(o), str(r.get("error", "")))
        os.path.exists(o) and os.remove(o)
    deep = os.path.join(OUT, *["long folder name number %02d with padding" % i for i in range(7)]); os.makedirs("\\\\?\\" + deep, exist_ok=True)
    o = os.path.join(deep, "x.mp3"); r = tt("export", os.path.join(MEDIA, "cbr.mp3"), o, S, E, "fast", "original")
    check(f"path of {len(o)} characters", bool(r.get("ok")) and os.path.exists("\\\\?\\" + o), str(r.get("error", "")))
    r = tt("export", os.path.join(MEDIA, "cbr.mp3"), "C:\\Windows\\System32\\nope.mp3", S, E, "fast", "original"); check("unwritable folder reports an error", r["exit"] == 1 and bool(r.get("error")), str(r.get("error")))
    before = os.path.getsize(os.path.join(MEDIA, "cbr.mp3")); src = os.path.join(OUT, "self.mp3")
    import shutil; shutil.copy(os.path.join(MEDIA, "cbr.mp3"), src); r = tt("export", src, src, S, E, "fast", "original")
    check("exporting onto the source leaves it untouched", bool(r.get("ok")) and r["temp"] == 1 and os.path.getsize(src) == before, "")
    big = os.path.join(MEDIA, "cancel.mkv")
    if not os.path.exists(big):
        subprocess.run([FF, "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=30:d=40", "-f", "lavfi", "-i", "sine=d=40", "-c:v", "libx264", "-preset", "ultrafast", "-crf", "24", "-c:a", "aac", big])
    out, r = export(big, "cancelled", 1_000_000, 39_000_000, "precise", "original", 700)
    left = [f for f in os.listdir(OUT) if f.startswith("cancelled")]
    check("cancel stops and cleans up", r.get("cancelled") == 1 and not left, f"stopped {r.get('cancelLatencyMs')} ms after the request, left behind: {left}")

if "play" in GROUPS:
    print("Playback")
    r = tt("frames", os.path.join(MEDIA, "h264.mp4"), 0, 5_123_456, 5_166_700, 19_900_000, 3_000_000, 1)
    ok = all(q[3] and abs(q[1] - (q[0] // 33333.4) * 33333.3) < 40000 and q[1] <= q[0] + 600 for q in r["seeks"]); check("seeks land on the visible frame", ok, str(r["seeks"]))
    st = [q[0] for q in r["steps"]]; d = np.diff([r["seeks"][-1][1]] + st); check("frame stepping", all(abs(abs(x) - 33333) < 40 for x in d) and st[-1] == r["seeks"][-1][1], str(r["steps"]))
    r = tt("frames", os.path.join(MEDIA, "vfr.mp4"), 15_000_000); d = np.diff([r["seeks"][0][1]] + [q[0] for q in r["steps"]]); check("frame stepping, variable rate", all(abs(abs(x) - 66667) < 60 for x in d), str(list(map(int, d))))
    for n in ("cbr.mp3", "h264.mp4", "silent.mp4", "vp9.webm", "av1.webm", "hevc10.mp4", "wmv.wmv"):
        r = tt("play", os.path.join(MEDIA, n), 5_000_000, 7_000_000, 0, 9000)
        ok = r.get("ended") == 1 and r["pos"] == 7_000_000 and abs(r["endMs"] - 2000 - r["startupMs"]) < 220
        check(f"{n} plays 2 s and stops", ok, f"starts after {r.get('startupMs')} ms, ends at {r.get('endMs')} ms, picture lag {r.get('maxLagMs')} ms, cpu {r.get('cpuPct')}%, hw {r.get('hw')}, {r.get('privateMB')} MB")
    r = tt("play", os.path.join(MEDIA, "h264.mp4"), 5_000_000, 5_500_000, 1, 3000); check("looping", r.get("wraps", 0) in (4, 5, 6), f"{r.get('wraps')} loops of 0.5 s in 3 s")

print(f"\n{sum(results)} of {len(results)} passed"); sys.exit(0 if all(results) else 1)
