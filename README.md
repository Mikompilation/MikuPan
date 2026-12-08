# What is MikuPan?
MikuPan is an in progress port of Fatal Frame 1 PS2 to PC running natively, no emulation. Still very early work.


![logo](resources/mikupan.png)

[![Discord](https://badgen.net/badge/icon/discord?icon=discord&label)](https://discord.gg/Ap4Sfcmwd9)
![Downloads](https://img.shields.io/github/downloads/Mikompilation/MikuPan/total)

# Build
For now, building in `debug` is highly recommended due to issues related to the `release` build. The build process was made to automatically fetch all required dependencies of the project.

## CMake presets
```powershell
cmake --preset debug
cmake --build --preset debug
```

Available native presets are `debug`, `release`, and `relwithdebinfo`.

There is one build for every release of the game: the executable holds an
engine for NTSC-U and one for PAL/EU, and starts the one that plays the game
data it finds.

## Assets
MikuPan needs your own copy of the game. If it cannot find the game data it asks for it on launch, and saves your choice under `[paths]` in `mikupan.ini`:

- **A disc image (`.iso`).** It is read as it is, so nothing is copied, and the cutscenes come with it.
- **`IMG_HD.BIN` and `IMG_BD.BIN`** from the disc. Cutscenes play if the `MOVIE` folders sit beside them.

Both Fatal Frame (NTSC-U) and Project Zero (PAL) work. NTSC-J (Japan) ISOs will *NOT* work as the game data, but one can add an undub, below.

To skip the question, copy the files to the folder containing the `MikuPan` executable, located at `{CMake-Build-Directory}/MikuPan`.

To play another release, select its disc image in **Settings > Game > Disc Image**, or its folder in **Data Folder**; what you selected last is played, from the next launch on. Other loose files in the data folder, such as movies, take priority over the ones on the disc image.


![logo](extern/required-files.png)

On first launch MikuPan converts the model and 2D textures of these files once
(a few seconds) into `IMG_TEX.BIN`, or `IMG_TEX_EU.BIN` for PAL, next to its
configuration; the game data itself is not modified. Delete that file to
convert again.

Optionally, run [sgdstitch](tools/sgdstitch/README.md) on the two files to merge
the small PS2-sized mesh batches of the 3D models: characters need about half
the draw calls while drawing the same triangles.

### Undub
With a copy of the Japanese release, *Zero* (SLPS-25074), MikuPan can play its
voices, sound effects and movies, and Miku's original model and textures (the
English releases changed her model), while text and menus stay those of your
release. In **Settings > Special**, select the Japanese disc image, or its
`IMG_HD.BIN` in a folder that also holds `IMG_BD.BIN` and the `MOVIE` folders,
and switch **Japanese Undub** on. It applies the next time MikuPan starts, and
the first start bakes Miku's original model into `IMG_TEX_UNDUB.BIN`, or
`IMG_TEX_EU_UNDUB.BIN` for PAL, next to `IMG_TEX.BIN`. Nothing is copied from the Japanese disc. The choice is saved
under `[undub]` in `mikupan.ini`.

## Windows
You need either `MinGW` or `Cygwin` with `gcc` and `CMake` in order to build `MikuPan`. `MSVC` with *CMake* will *ALSO* work. 

## Linux
`GCC`, `CMake`, `Make` and `Git` are required to build `MikuPan`.
FFmpeg is built automatically with only MPEG-1/2 video decoding, MPEG program
stream demuxing, MPEG elementary-stream probing, local file access and colour conversion. Movie audio uses
MikuPan's own decoder; FFmpeg audio codecs and resampling are disabled.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

To reuse shader bytecode already generated or downloaded, configure with
`-DMIKUPAN_COMPILE_SHADERS=OFF`.

## macOS
macOS is not officially supported: the maintainers have no Apple hardware to
actively test on, so it may break between releases. It has been verified to
build and run on Apple Silicon by contributors. Building needs the Xcode Command Line Tools
(`xcode-select --install`) plus `cmake`, `ninja` and `git` from Homebrew:

```sh
brew install cmake ninja git
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

SDL3, FFmpeg and SDL_shadercross are fetched and compiled from source during the
build; the first configure/build is slow because shadercross includes
DirectXShaderCompiler. The renderer uses the Metal backend of SDL_GPU, so no
Vulkan/MoltenVK install is needed. The result is a bare `build/MikuPan/MikuPan`
executable rather than a `.app` bundle.

## Android
Android builds use the NDK CMake toolchain and produce a debug-signed APK with
the `MikuPan-apk` target. Requirements: Android SDK 35 or newer, Android NDK
r28c or newer, Java JDK, Ninja, and a `zip` executable.

Android FFmpeg is consumed as prebuilt shared libraries. The preferred layout is
a merged `libffmpeg.so` for each ABI:

```text
extern/ffmpeg/android/arm64-v8a/include
extern/ffmpeg/android/arm64-v8a/lib/libffmpeg.so
```

The library may also live directly in the ABI folder:

```text
extern/ffmpeg/android/arm64-v8a/include
extern/ffmpeg/android/arm64-v8a/libffmpeg.so
```

The legacy local folder name is also supported:

```text
extern/ffmpeg/include
extern/ffmpeg-android/arm64-v8a/libffmpeg.so
```

Split FFmpeg libraries are also supported:

```text
extern/ffmpeg/android/arm64-v8a/include
extern/ffmpeg/android/arm64-v8a/lib/libavcodec.so
extern/ffmpeg/android/arm64-v8a/lib/libavformat.so
extern/ffmpeg/android/arm64-v8a/lib/libavutil.so
extern/ffmpeg/android/arm64-v8a/lib/libswscale.so
extern/ffmpeg/android/arm64-v8a/lib/libswresample.so
```

The default root is `extern/ffmpeg/android`. Set
`MIKUPAN_ANDROID_FFMPEG_ROOT` if your FFmpeg Android package lives somewhere
else. The root must contain ABI folders such as `arm64-v8a`.

If your headers are not under the ABI folder, set
`MIKUPAN_ANDROID_FFMPEG_INCLUDE_DIR` to the directory that contains
`libavcodec/avcodec.h`.

For a single merged library in a custom location, set
`MIKUPAN_ANDROID_FFMPEG_LIBRARY` directly to `libffmpeg.so`.

All native Android shared libraries must be compatible with 16 KB page-size
devices. MikuPan's Android build passes `-Wl,-z,max-page-size=16384` for
libraries it links locally, including SDL3. Prebuilt FFmpeg `.so` files must be
built with the same linker flag before they are packaged into the APK.

Example arm64 build:

```powershell
$env:ANDROID_HOME="C:\Users\willi\AppData\Local\Android\Sdk"
$env:ANDROID_NDK_HOME="$env:ANDROID_HOME\ndk\27.0.12077973"

$ninja="$env:ANDROID_HOME\cmake\3.22.1\bin\ninja.exe"
$bash="C:\msys64\usr\bin\bash.exe"
$make="C:\msys64\usr\bin\make.exe"
$zip="C:\msys64\usr\bin\zip.exe"

$buildTools="$env:ANDROID_HOME\build-tools\37.0.0"
$jbr="C:\Program Files\Android\Android Studio\jbr\bin"

cmake -S . -B cmake-build-android-arm64 -G Ninja `                
   -DCMAKE_MAKE_PROGRAM="$ninja" `
   -DBASH_EXECUTABLE="$bash" `
   -DMAKE_EXECUTABLE="$make" `
   -DCMAKE_TOOLCHAIN_FILE="$env:ANDROID_NDK_HOME\build\cmake\android.toolchain.cmake" `
   -DSDL_ANDROID_HOME="$env:ANDROID_HOME" `
   -DANDROID_ABI=arm64-v8a `
   -DANDROID_PLATFORM=android-21 `
   -DANDROID_STL=c++_static `
   -DCMAKE_BUILD_TYPE=Release

cmake --build cmake-build-android-arm64 --target MikuPan-apk
```

The APK is written to `cmake-build-android-arm64/MikuPan.apk`. You can also use
`install-MikuPan`, `start-MikuPan`, and `uninstall-MikuPan` targets when `adb` is
available. Set `-DMIKUPAN_ANDROID_APK=OFF` if you only want the Android native
`libmain.so` build.

The packaging automatically bundles the NDK's `libc++_shared.so` into
`lib/<abi>/` whenever it is needed — either because `-DANDROID_STL=c++_shared`
was used, or because a prebuilt library being packaged (such as FFmpeg) was
itself built against the shared C++ runtime. This prevents the app from crashing
on launch with "library libc++_shared.so not found". With `c++_static` and
prebuilt libraries that do not link the shared runtime, it is not bundled.

The APK packages MikuPan's own `resources/` directory. The Fatal Frame data is
not packaged; after installing, copy the required files to the app data folder:

```powershell
adb shell mkdir -p /sdcard/Android/data/io.github.mikompilation.mikupan/files
adb push IMG_HD.BIN /sdcard/Android/data/io.github.mikompilation.mikupan/files/IMG_HD.BIN
adb push IMG_BD.BIN /sdcard/Android/data/io.github.mikompilation.mikupan/files/IMG_BD.BIN
```

On Android 11 and newer, normal file managers usually cannot write to
`/sdcard/Android/data/...`. For a user-managed folder, put the files somewhere
like `Documents/MikuPan`, then use MikuPan's in-game folder picker to grant
access to that folder.

**Smooth 2D sprites** in renderer settings enables optional bilinear
magnification for UI sprites. It defaults to on; use **Save Configuration**
to retain changes. Effects and screen captures keep their original filtering.

# Releases
Builds are published as numbered releases (`vMAJOR.MINOR.PATCH`), which replace
the old nightly build. Every push to `main` that changes what ships (`src/`,
`sdk/`, `vu1/`, `iop_orig/`, `resources/`, `extern/`, `cmake/`,
`CMakeLists.txt`) becomes the next patch release:
`.github/workflows/Release.yml` takes the highest `vX.Y.Z` tag, adds one
(`v0.0.1` first), builds the one executable, which plays both the NTSC-U and
PAL releases, for Windows, Linux and macOS, and publishes the zips under the
new tag. Docs and tooling pushes release nothing,
and a failed build leaves its number unused. The last nightly is kept
as the `nightly-old` pre-release, so its download count stays visible;
the first numbered release moves it there and writes the nightly total into
its notes.

Run the workflow by hand (**Actions → Release → Run workflow**) to:

- raise the minor or major number instead (**bump**);
- release exactly the version you type (**version**, e.g. `1.0.0`), whatever the
  count says. A version with a label (`1.0.0-rc.1`) is published as a
  pre-release, and the count carries on from the last plain `vX.Y.Z`.

A manual run releases `main` only. Releases run one at a time, and GitHub keeps
only one run waiting: a push to `main` while a release is building replaces a
manual run that is still waiting, so start that one again once it shows as
cancelled.

Each release lists the **Additions** and **Fixes** since the one before, one
line per commit. A commit is sorted by its subject: one that starts with *Fix*,
*Correct*, *Restore*, *Prevent*... or says something was broken, crashed or no
longer happens is a fix, and anything else an addition. Merges and commits that
touch only docs or CI are left out. To choose for yourself, put a line in the
commit message:

```
Release-note: fix        (or: addition, skip)
```

A release build shows its number as the version (`vX.Y.Z`); any other build
shows `git describe`.

| zip | built with |
|---|---|
| `MikuPan_unified_windows_vX.Y.Z.zip` | MinGW (MSYS2) on `windows-latest` |
| `MikuPan_unified_linux_vX.Y.Z.zip` | gcc-14 in Valve's Steam Runtime 3 SDK (Steam Deck; glibc 2.31 or newer) |
| `MikuPan_unified_macos_vX.Y.Z.zip` | AppleClang on `macos-latest` |

# PS2 save transfer

Open **Settings → PS2 save transfer…** in the overlay to transfer gameplay saves.
Import Japanese (SLPS-25074), US (SLUS-20388), European (SLES-50821),
Korean (SCPS-56008), or Asian (SCPS-55043) saves into either release. The source region is detected from the
save files. For export, choose the original game's region before the format.
Cross-region exports to Europe default to English/PAL; imports into the EU release
use its current language and display settings.

Import from an extracted save folder, an 8 MB memory card, or a PSU/MAX/XPS/SPS/CBS
archive. Imports create numbered PC saves, or replace a selected save.
For export, choose up to three PC saves and assign their PS2 slots. Export formats are:

- **ECC (.ps2):** a memory card with spare/ECC bytes, for PCSX2.
- **Raw (.bin):** an 8 MB card without ECC bytes, for OPL.
- **PSU (.psu):** an EMS archive, for uLaunchELF and PS2 save-transfer tools.
- **MAX (.max):** an Action Replay MAX archive.
- **XPS/SPS (.xps/.sps):** an X-Port V2 / SharkPort archive.
- **CBS (.cbs):** a CodeBreaker archive.
- **Extracted folder:** the game's save files, for tools that accept folders.

Archives contain this game's selected saves, not an entire memory card. Card
exports create a blank card populated with the selected saves. Choosing a format
opens its picker; confirming the destination exports immediately. Missing
extensions are added automatically; existing output files/folders are refused.
Load imported saves normally afterward, and close the game's save/load screen
before transferring.
Embedded photographs and battle records are retained. Saves with an active
wandering soul must be saved again after it disappears before conversion.
Cross-region conversion resets the control layout and preserves existing
photographs, documents and earned camera upgrades; it does not recalculate
regional bonus unlocks. Unsupported revisions, unfinished quest-item transfers,
and positions blocked by a different regional map are refused with an explanation.
For a card containing multiple Fatal Frame regions, choose its save region
in the transfer wizard.

## HD font textures

HD fonts are bundled for the US and EU versions. Enable **Use HD Fonts when
available** in the Game settings, or **HD Font Textures (if available)** in
ImGui. The original font is used when no matching replacement is available.

Replacement packs go in `resources/fonts/<fingerprint>/` beside the executable.
Each fingerprint identifies the original font, so different languages and
modified fonts can use separate replacements.

To export the original atlases for a replacement pack:

```sh
cmake --build build --target MikuPanFontTool
./build/MikuPan/MikuPanFontTool --data path/to/game-data --region us --out font-originals
```

Use `--region eu` for the EU language sets, or `--pk2 path/to/font.pk2` instead
of `--data` to export an individual font pack. The exporter leaves existing
output folders untouched.

Edit or upscale the exported PNGs, keeping their filenames, glyph layout and
transparency. Uniform 1×, 2×, 3× and 4× sizes are supported. Copy the resulting
fingerprint folder into `resources/fonts/` and restart the game.

# Xbox costumes

The Xbox version added costumes for Miku: a China dress, three kimonos (with a
paper lantern in place of the flashlight), a school uniform (PAL disc only),
and its own builds of Normal and Special 1-3. To play in them, open
**Options -> Special -> Xbox Costumes**, choose **Import**, and select the folder
of your own Xbox copy of the game: the one holding `default.xbe`, or any
folder below it. The models, textures and animations are converted into
`xbox/` in the user folder, and Story Mode's costume row offers them after the
PS2 costumes. Battle Mode keeps to the PS2 costumes.

An October 2002 prototype can be imported too; its camera and flashlight
models use an older layout, so the PS2 ones stand in. A save made with an
Xbox costume loads as Normal when the costume is not installed, and is
exported to PS2 memory cards with Normal.

# Special Thanks
Thank you to prinsep for making the logo!
