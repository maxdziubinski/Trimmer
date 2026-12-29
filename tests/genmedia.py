"""Creates test media whose content identifies its own position.

Audio: seeded band-limited noise, so any excerpt can be located to the sample by
cross-correlation. Video: every frame carries its number as a 16-bit barcode.
Usage: genmedia.py <ffmpeg.exe> <output folder> [long]
"long" instead adds the multi-hour files for perf.py (4 GB) to a folder that is already filled.
"""
import os, subprocess, sys, wave
from concurrent.futures import ThreadPoolExecutor
import numpy as np

FF, OUT = os.path.abspath(sys.argv[1]), sys.argv[2]
os.makedirs(OUT, exist_ok=True)
P = lambda n: os.path.join(OUT, n)
RATE, SECS = 44100, 30
W, H, FPS = 320, 192, 30

def ff(*a, stdin=None):
    r = subprocess.run([FF, "-v", "error", "-y", *a], input=stdin, capture_output=True)
    if r.returncode: print("FAILED", a[-1], r.stderr.decode(errors="replace")[-400:])

if "long" in sys.argv[3:]:
    loop = lambda src, times, out, *a: ff("-stream_loop", str(times - 1), "-i", P(src), *(a or ("-c", "copy")), P(out))
    if not os.path.exists(P("cancel.mkv")):
        ff("-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=30:d=40", "-f", "lavfi", "-i", "sine=d=40", "-c:v", "libx264", "-preset", "ultrafast", "-crf", "24", "-c:a", "aac", P("cancel.mkv"))
    with ThreadPoolExecutor(3) as ex:
        for j in [("cbr.mp3", 360, "long3h.mp3"), ("vbr.mp3", 1200, "long10h_vbr.mp3", "-c", "copy", "-write_xing", "0"), ("h264.mp4", 540, "long3h.mp4"),
                  ("a.flac", 120, "long1h.flac", "-c:a", "flac", "-compression_level", "0"), ("cancel.mkv", 30, "big1080p.mp4")]: ex.submit(loop, *j)
    sys.exit()

def noise(n, rate, seed=1):
    x = np.random.default_rng(seed).standard_normal(n)
    f = np.fft.rfft(x); q = np.fft.rfftfreq(n, 1 / rate)
    f[(q < 100) | (q > 6000)] = 0
    x = np.fft.irfft(f, n)
    env = 0.35 + 0.3 * np.sin(2 * np.pi * np.arange(n) / rate / 3.7) ** 2
    return x / np.abs(x).max() * env

def write_wav(name, rate, secs, ch=2, bits=16):
    n = int(rate * secs)
    L = noise(n, rate); d = np.stack([L] + [np.roll(L, 7) * 0.8] * (ch - 1), 1)
    with wave.open(P(name), "wb") as w:
        w.setnchannels(ch); w.setsampwidth(bits // 8); w.setframerate(rate)
        if bits == 16: w.writeframes((d * 32000).astype("<i2").tobytes())
        else:
            v = (d * 8.3e6).astype("<i4"); w.writeframes(v.view("u1").reshape(-1, 4)[:, :3].tobytes())

def frames(count):
    y, x = np.mgrid[0:H, 0:W]
    for i in range(count):
        g = ((x + i * 3) % 256 // 2 + y // 4 + 30).astype("u1")
        for b in range(16):
            g[8:40, 8 + b * 19: 8 + b * 19 + 17] = 235 if i >> b & 1 else 16
        yield g.tobytes()

write_wav("master.wav", RATE, SECS)
write_wav("a24.wav", 48000, 10, 2, 24)
write_wav("mono.wav", 22050, 10, 1)
write_wav("short.wav", 44100, 0.05)
M = P("master.wav")
# lossless master video with barcode, 20 s
raw = b"".join(frames(FPS * 20))
ff("-f", "rawvideo", "-pix_fmt", "gray", "-s", f"{W}x{H}", "-r", str(FPS), "-i", "-", "-i", M, "-t", "20", "-c:v", "libx264", "-qp", "0", "-preset", "ultrafast",
   "-pix_fmt", "yuv420p", "-c:a", "pcm_s16le", P("vmaster.mkv"), stdin=raw)
V = P("vmaster.mkv")
with open(P("subs.srt"), "w", encoding="utf8") as f:
    for i in range(10): f.write(f"{i+1}\n00:00:{i*2:02d},000 --> 00:00:{i*2+1:02d},500\nLine {i}\n\n")
X = ["-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p", "-g", "90", "-sc_threshold", "0"]
ff("-f", "lavfi", "-i", "color=red:s=200x200:d=1", "-frames:v", "1", P("cover.jpg"))
jobs = [
    ("-i", M, "-b:a", "192k", P("cbr.mp3")), ("-i", M, "-q:a", "2", P("vbr.mp3")),
    ("-i", M, "-q:a", "2", "-write_xing", "0", P("vbr_noheader.mp3")),
    ("-i", M, P("a.flac")), ("-i", M, "-b:a", "160k", P("a.m4a")), ("-i", M, "-b:a", "160k", P("raw.aac")),
    ("-i", M, "-c:a", "alac", P("alac.m4a")), ("-i", M, "-c:a", "libvorbis", "-q:a", "5", P("a.ogg")),
    ("-i", M, "-b:a", "128k", P("a.opus")), ("-i", M, "-b:a", "160k", P("a.wma")), ("-i", P("a24.wav"), P("a24.flac")),
    ("-i", V, *X, "-c:a", "aac", "-b:a", "160k", P("h264.mp4")), ("-i", V, *X, "-c:a", "aac", P("h264.mov")), ("-i", V, *X, "-c:a", "aac", P("h264.m4v")),
    ("-i", V, *X, "-c:a", "libmp3lame", P("h264.mkv")), ("-i", V, *X, "-c:a", "aac", P("h264.ts")),
    ("-i", V, *X, "-bf", "0", "-c:a", "aac", P("nobf.mp4")),
    ("-i", V, "-c:v", "libx265", "-crf", "22", "-pix_fmt", "yuv420p10le", "-x265-params", "keyint=90:log-level=none", "-tag:v", "hvc1", "-c:a", "aac", P("hevc10.mp4")),
    ("-i", V, "-c:v", "libvpx-vp9", "-crf", "30", "-b:v", "0", "-cpu-used", "6", "-g", "90", "-c:a", "libopus", P("vp9.webm")),
    ("-i", V, "-c:v", "libsvtav1", "-preset", "10", "-g", "90", "-c:a", "libopus", P("av1.webm")),
    ("-i", V, "-c:v", "mpeg4", "-q:v", "3", "-g", "60", "-bf", "2", "-c:a", "libmp3lame", P("xvid.avi")),
    ("-i", V, "-c:v", "wmv2", "-q:v", "3", "-g", "60", "-c:a", "wmav2", P("wmv.wmv")),
    ("-i", V, "-c:v", "mpeg2video", "-q:v", "3", "-g", "15", "-bf", "2", "-c:a", "mp2", P("mpeg2.mpg")),
    ("-i", V, "-c:v", "prores_ks", "-c:a", "pcm_s16le", P("prores.mov")),
    # variable frame rate: drop a changing share of the frames, keep timestamps
    ("-i", V, "-vf", "select='if(lt(t,7),1,if(lt(t,14),not(mod(n,3)),not(mod(n,2))))'", "-fps_mode", "vfr", *X, "-c:a", "aac", P("vfr.mp4")),
    # several streams: 2 audio, subtitles, chapters kept by matroska
    ("-i", V, "-i", M, "-i", P("subs.srt"), "-map", "0:v", "-map", "0:a", "-map", "1:a", "-map", "2:s", "-t", "20", *X, "-c:a:0", "aac", "-c:a:1", "ac3", "-c:s", "srt",
     "-metadata:s:a:0", "language=eng", "-metadata:s:a:1", "language=deu", P("multi.mkv")),
    ("-i", V, "-an", *X, P("silent.mp4")),
    ("-i", V, "-t", "0.2", *X, "-c:a", "aac", P("short.mp4")),
    ("-itsoffset", "1.5", "-i", M, "-i", V, "-map", "1:v", "-map", "0:a", "-t", "20", *X, "-c:a", "aac", P("lateaudio.mkv")),
    ("-i", M, "-i", P("cover.jpg"), "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic", "-metadata", "title=Tr\u00e4ck", P("cover.mp3")),
]
with ThreadPoolExecutor(4) as ex: list(ex.map(lambda j: ff(*j), jobs))
ff("-display_rotation:v:0", "-90", "-i", P("h264.mp4"), "-c", "copy", P("rotated.mp4"))
uni = P("Ünï çødé 測試 – файл")
os.makedirs(uni, exist_ok=True)
import shutil
shutil.copy(P("cbr.mp3"), os.path.join(uni, "sóng 歌 🎵 & 100% (1).mp3")); shutil.copy(P("h264.mp4"), os.path.join(uni, "vidéo 動画.mp4"))
b = open(P("h264.mp4"), "rb").read()
open(P("truncated.mp4"), "wb").write(b[: len(b) // 2])
m = bytearray(open(P("cbr.mp3"), "rb").read()); rng = np.random.default_rng(3)
for k in rng.integers(2000, len(m), 400): m[k] = int(rng.integers(256))
open(P("damaged.mp3"), "wb").write(m)
t = bytearray(open(P("h264.ts"), "rb").read())
for k in rng.integers(100000, len(t), 200): t[k] = int(rng.integers(256))
open(P("damaged.ts"), "wb").write(t)
open(P("garbage.mp4"), "wb").write(rng.bytes(50000)); open(P("empty.mp3"), "wb").close(); open(P("text.wav"), "w").write("not audio " * 50)
print(len(os.listdir(OUT)), "entries")
