# Trimmer

A small, fast audio and video trimmer for Windows 10 and 11 (x64). Open a file, pick a part, export it, done.

**[Download the latest release](https://github.com/maxdziubinski/Trimmer/releases/latest)** (`Trimmer-1.0-win-x64.zip`, 17 MB)

Portable: unzip anywhere and run `Trimmer.exe`. Nothing to install, no network access, no background services. Keep the `lib` folder beside the program. Settings go to `Trimmer.ini` next to it, or to `%LOCALAPPDATA%` if that folder is read-only. You can also drop a file onto `Trimmer.exe` or use *Open with*.

![Trimmer with an audio file open](docs/screenshot.png)

## Using it

1. **Open** a file, or drop it on the window.
2. **Select** by dragging across the waveform, dragging the two handles, typing times, or pressing `I` and `O` while listening.
3. **Trim & Export** (`Ctrl+S`). The original is never touched unless you explicitly confirm replacing it.

The line at the bottom always says what the export will do, and afterwards whether the result differs from the selection.

### Fast or Precise

| | Fast, lossless | Precise |
|---|---|---|
| MP3, M4A/AAC, Opus | Copied without re-encoding. Exact in players with gapless support; others play a few hundredths of a second extra at each end | Exact to the sample, re-encoded at the source bitrate or better |
| WAV, FLAC, Apple Lossless | Exact to the sample and bit-identical | Same |
| Ogg Vorbis, WMA, raw AAC | Copied; edges fall on packets (up to about 50 ms early) | Exact to the sample (raw AAC and WMA files cannot record the encoder's delay of 25 to 50 ms) |
| Video | Copied. Starts at the keyframe before your selection; the extra part is hatched on the timeline | Exact to the frame. Re-encoded with x264 (CRF 17), x265 (CRF 18) or VP9, unless the cut happens to fall on keyframes, in which case it is copied |

Resolution, frame timing (including variable frame rates), rotation, colour information, tags and chapters are kept, as are all audio tracks, and subtitles the target format can hold. 10-bit HEVC stays 10-bit HEVC. For video files, *Extract audio as* offers the original audio track without conversion.

### Keys

| | |
|---|---|
| `Space` / `P` / `L` | Play or pause / play selection / loop selection |
| `I` / `O` / `Ctrl+A` | Set start / set end / select everything |
| `Left`, `Right` (with `Shift`) | Seek 1 s (10 s) |
| `,` `.` | Previous, next frame; 10 ms steps for audio |
| `Home` / `End` | Beginning / end |
| Mouse wheel, `+` `-` | Zoom. `Shift`+wheel or middle-drag pans, `Z` zooms to the selection, `0` shows everything |
| `W` | Waveform for video |
| `Ctrl+O` / `Ctrl+S` / `Esc` | Open / export / cancel a drag, an edit or an export |

In a time field, `Up` and `Down` nudge by one frame or 10 ms.

## Building

```powershell
.\build.ps1            # program, portable folder and ZIP in dist\
.\build.ps1 -Tests     # also the command-line test tool
```

Needs Visual Studio 2019 or later (or Build Tools) with the C++ workload and a Windows SDK. The FFmpeg DLLs are included in `third_party\ffmpeg`; `scripts\build-ffmpeg.ps1` rebuilds them from official source.

Tests need Python with `numpy` and `pillow`, plus any full FFmpeg as an independent reference:

```powershell
python tests\genmedia.py C:\path\ffmpeg.exe tests\media
python tests\run.py C:\path\ffmpeg.exe
python tests\ui_test.py
python tests\genmedia.py C:\path\ffmpeg.exe tests\media long   # 4 GB of long files, only for perf.py
python tests\perf.py
```

## How it is put together

| | |
|---|---|
| `main.cpp`, `timeline.cpp`, `gfx.cpp` | Window, waveform view and drawing. Win32 and GDI only, no GPU |
| `media.cpp` | FFmpeg access: probing, exact seeking, decoding one stream |
| `waveform.cpp` | Peaks in at most 1 million buckets whatever the length; fine detail decoded on demand |
| `player.cpp`, `video.cpp` | WASAPI audio as the clock; D3D11 hardware decoding and drawing |
| `exporter.cpp` | Copy and re-encode paths, cut analysis |

FFmpeg is linked as DLLs that load when the first file is opened; Direct3D loads only for video. Exports run inside the program, so there are no helper processes to be left behind, and write to a temporary file that gets its real name only once complete.

## Limits

- Fast video cuts can only start on keyframes. Partial re-encoding around the cut ("smart rendering") was left out on purpose: joining two differently encoded parts breaks playback in too many players.
- Precise exports of 4K video use 2 to 3 GB of memory while they run.
- Text subtitles are not converted between formats; ones the target cannot hold are left out, and Trimmer says so.
- AVI and MPEG-2 files can only be cut on their fixed frame grid.
- Protected (DRM) files cannot be opened.
- Developed and tested on one Windows 10 PC with an AMD GPU. Windows 11 and other GPUs should work but are untested.

## Licence

Trimmer's own code is under the [MIT licence](LICENSE).

The FFmpeg DLLs in `third_party/ffmpeg` are not: they include x264 and x265 and are therefore GPL 2 or later. A packaged copy of Trimmer that contains them has to be passed on under the GPL as a whole, with the corresponding source offered. To avoid that, build FFmpeg without `--enable-gpl` and those two encoders; Trimmer's H.264 and HEVC re-encoding then stops working. The source of FFmpeg, x264, x265, LAME and mpg123 is attached to each release. Third-party licences and further source locations are in [`licenses`](licenses/README.txt).
