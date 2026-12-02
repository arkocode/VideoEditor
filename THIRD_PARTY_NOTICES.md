# Third-party notices

The Windows builds use replaceable Qt, MLT, and FFmpeg DLLs. You may replace those libraries with compatible builds and debug those modifications under their respective licenses. The dependency scripts and build guide identify how the release is put together. Third-party license texts shipped with VideoEditor are in `licenses/`.

| Component | Source and build information |
| --- | --- |
| Qt 6.11.3, LGPL-3.0 with bundled third-party notices | [Qt source release and module archives](https://download.qt.io/archive/qt/6.11/6.11.3/submodules/). The installer uses Qt Base, Multimedia, and SVG from the Windows MSVC x64 distribution. See the `LICENSES` directory and module attribution files in the archives. |
| MLT 7.42.0, LGPL-2.1 or later | [MLT source](https://github.com/mltframework/mlt/tree/v7.42.0). `dependencies/build-mlt.ps1` builds the core, avformat, and SDL2 modules with the GPL module options disabled. |
| FFmpeg, LGPL-3.0 or later build | [Exact FFmpeg source revision](https://github.com/FFmpeg/FFmpeg/tree/8524289d26) and [FFmpeg-Builds build scripts and dependency recipes](https://github.com/FFmpeg-Builds/FFmpeg-Builds/tree/c749f2e6531ef8ff4b83c5babe7af739d5243aa6). Uses the [November 28, 2026 Windows x64 LGPL shared build](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-11-28-13-45). |
| SDL 2.32.10, zlib license | [SDL release and source](https://github.com/libsdl-org/SDL/releases/tag/release-2.32.10). |
| dirent, dlfcn-win32, GNU libiconv, PThreads4W | The exact [vcpkg baseline](https://github.com/microsoft/vcpkg/tree/12dcccadfe573d0eaa6c67a968413ded7805d256/ports) records each version, upstream source archive and patch set. See `ports/dirent`, `ports/dlfcn-win32`, `ports/libiconv`, and `ports/pthreads`. |
| Microsoft Visual C++ runtime | Redistributed from the Visual Studio installation. [Microsoft Visual C++ redistribution documentation](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files). |

The Inno Setup compiler creates the Windows installer. [Inno Setup source and license](https://github.com/jrsoftware/issrc).

A source archive for the bundled library versions is available next to the executable downloads on the [VideoEditor releases page](https://github.com/arkocode/VideoEditor/releases).
