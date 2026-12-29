#!/bin/bash
# Builds the slim FFmpeg DLLs used by Trimmer. Runs inside MSYS2 UCRT64; normally
# started by scripts/build-ffmpeg.ps1, which fetches the source and the toolchain.
#   usage: build-ffmpeg.sh <ffmpeg-source-dir> <build-dir> <install-dir>
set -e
SRC=$(cygpath -u "$1"); BLD=$(cygpath -u "$2"); OUT=$(cygpath -u "$3")
mkdir -p "$BLD"; cd "$BLD"

# The codec libraries are linked into the DLLs. A global -static would also hide
# FFmpeg's own import libraries, so instead the linker first searches a folder
# that holds nothing but the static archives we want.
mkdir -p static
for l in x264 x265 vpx mp3lame mpg123 opus vorbis vorbisenc ogg dav1d z winpthread pthread stdc++; do
  cp "$MINGW_PREFIX/lib/lib$l.a" static/ 2>/dev/null || true
done
cp "$(gcc -print-file-name=libstdc++.a)" "$(gcc -print-file-name=libgcc_eh.a)" static/
cp static/libgcc_eh.a static/libgcc_s.a  # x265 asks for the shared unwinder by name

# Every native decoder, demuxer and parser stays in: reading must be broad.
# Only what the exporter can produce is compiled for writing.
ENC=libx264,libx265,libvpx_vp9,mpeg4,mpeg2video,wmv2
ENC=$ENC,libmp3lame,aac,libopus,libvorbis,flac,alac,wmav2,ac3,eac3,mp2
ENC=$ENC,pcm_u8,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le,pcm_f64le,pcm_s16be,pcm_s24be,pcm_s32be
MUX=mp4,mov,ipod,tgp,matroska,matroska_audio,webm,avi,asf,mpegts,mpeg2vob,flv
MUX=$MUX,mp3,mp2,wav,w64,flac,ogg,oga,opus,adts,ac3,eac3,dts,truehd,aiff,caf,wv,tta,amr

[ -f ffbuild/config.mak ] && [ -n "$KEEP_CONFIG" ] ||
"$SRC/configure" --prefix="$OUT" --arch=x86_64 --target-os=mingw64 \
  --enable-shared --disable-static --disable-programs --disable-doc --disable-debug \
  --disable-avdevice --disable-avfilter --disable-network --disable-autodetect \
  --enable-w32threads --enable-zlib --enable-d3d11va --enable-gpl \
  --enable-libx264 --enable-libx265 --enable-libvpx --enable-libmp3lame \
  --enable-libopus --enable-libvorbis --enable-libdav1d \
  --disable-decoder=libopus,libvorbis,libvpx_vp8,libvpx_vp9 \
  --disable-encoders --enable-encoder=$ENC \
  --disable-muxers --enable-muxer=$MUX \
  --disable-protocols --enable-protocol=file \
  --pkg-config-flags=--static --extra-ldflags="-L$PWD/static -static-libgcc -static-libstdc++" --extra-libs="-lmpg123 -lshlwapi"
make -j"${JOBS:-$(nproc)}" V=0 >make.log 2>&1 || { tail -40 make.log; exit 1; }
make install >install.log 2>&1
grep -E '^#define (CONFIG_(GPL|VERSION3|NONFREE)|FFMPEG_LICENSE)' config.h || true
# The .def files let MSVC's lib.exe create import libraries.
mkdir -p "$OUT/lib"; cp -v lib*/*.def "$OUT/lib/" 2>/dev/null || true
ls -la "$OUT/bin"
