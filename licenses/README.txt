Trimmer's own source code is under the MIT licence. See Trimmer-MIT.txt here, or
LICENSE in the source tree. The package as a whole, with the DLLs described
below, is covered by the GNU General Public License, version 2 or later.

The DLLs in the "lib" folder are FFmpeg 9.0.3, built with --enable-gpl. FFmpeg is
LGPL 2.1 or later; together with x264 and x265 the result is GPL 2 or later:

  FFmpeg        FFmpeg-LICENSE.md, LGPL-2.1.txt, GPL-2.0.txt   https://ffmpeg.org
  x264          GPL-2.0.txt                                    https://www.videolan.org/developers/x264.html
  x265          GPL-2.0.txt                                    https://www.x265.org
  LAME          LGPL (see LGPL-2.1.txt)                        https://lame.sourceforge.io
  mpg123        mpg123.txt (LGPL 2.1)                          https://www.mpg123.de
  libvpx        libvpx.txt, libvpx-PATENTS.txt (BSD)           https://www.webmproject.org
  dav1d         dav1d.txt (BSD)                                https://code.videolan.org/videolan/dav1d
  Opus          opus.txt (BSD)                                 https://opus-codec.org
  Ogg, Vorbis   libogg.txt, libvorbis.txt (BSD)                https://xiph.org
  zlib          zlib.txt                                       https://zlib.net
  GCC runtime   GPL-3.0.txt with GCC-runtime-exception.txt     https://gcc.gnu.org
  winpthreads   winpthreads.txt (MIT and BSD)                  https://www.mingw-w64.org

Complete corresponding source: Trimmer's source tree contains
scripts/build-ffmpeg.ps1 and build-ffmpeg.sh, which fetch the exact FFmpeg source
release and state every build option. The codec libraries are unmodified MSYS2
packages; their versions are in third_party/ffmpeg/VERSIONS.txt and their sources
at https://repo.msys2.org/mingw/sources/. If you pass Trimmer on to others, the GPL
asks you to offer them this source as well.

Some formats (such as H.264, HEVC and AAC) are covered by patents in some countries.
