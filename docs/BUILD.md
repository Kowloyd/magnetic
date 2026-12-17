# Building MAGNETIC

One codebase builds on every system. The formats depend on the system:

| System | Formats | Compiler |
|---|---|---|
| Windows 10/11 x64 | VST3, CLAP, Standalone | Visual Studio 2022 (MSVC) |
| macOS 11+ (one universal binary for Apple Silicon and Intel) | VST3, AU, CLAP, Standalone | Xcode 15+ |
| Linux x86-64 | VST3, CLAP, Standalone | GCC 11+ or Clang 14+ |

AAX is not built: it needs the Avid AAX SDK and PACE code signing.

You need CMake 3.22 or newer and git on every system. CMake downloads JUCE 8.0.12 and clap-juce-extensions during configuration, so the first configure needs internet access. To use a local JUCE instead, add `-DMAGNETIC_JUCE_DIR=/path/to/JUCE`.

The built plugins end up in `build/Magnetic_artefacts/Release/<format>/`. To install them, see [INSTALL.md](INSTALL.md).

## Windows

1. Install the following:
   - **Visual Studio 2022** (Community is fine) with the workload *Desktop development with C++*.
   - **CMake** (included with Visual Studio, or from cmake.org).
   - **Git**.
   - **NuGet** (`winget install Microsoft.NuGet`).
2. Get the WebView2 SDK, which is used to show the interface:

   ```bat
   nuget install Microsoft.Web.WebView2 -OutputDirectory C:\wv2
   ```

3. In *x64 Native Tools Command Prompt for VS 2022*, run from the project folder:

   ```bat
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DJUCE_WEBVIEW2_PACKAGE_LOCATION=C:/wv2
   ```

   ```bat
   cmake --build build --config Release --target Magnetic_VST3 Magnetic_CLAP Magnetic_Standalone
   ```

   Result: `MAGNETIC.vst3`, `MAGNETIC.clap` and `MAGNETIC.exe`. The WebView2 runtime is part of Windows 10/11.

## macOS

1. Install the following:
   - **Xcode** from the App Store. Open it once to accept the licence.
   - **CMake**: `brew install cmake` or the installer from cmake.org.
2. From the project folder, run:

   ```bash
   cmake -S . -B build -G Xcode -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
   ```

   ```bash
   cmake --build build --config Release --target Magnetic_VST3 Magnetic_AU Magnetic_CLAP Magnetic_Standalone
   ```

   Result: `MAGNETIC.vst3`, `MAGNETIC.component` (AU, for Logic and GarageBand), `MAGNETIC.clap` and `MAGNETIC.app`, each one universal (arm64 + x86_64).
3. Optional: check the AU the way Logic does.

   ```bash
   cp -R build/Magnetic_artefacts/Release/AU/MAGNETIC.component ~/Library/Audio/Plug-Ins/Components/
   ```

   ```bash
   auval -v aumu Mgnt Fone
   ```

The plugins are signed ad hoc only. On another Mac, clear the quarantine flag as described in INSTALL.md, or sign and notarise them with your Developer ID.

## Linux (Debian/Ubuntu; Fedora package names are in INSTALL.md)

1. Install the build dependencies:

   ```bash
   sudo apt-get install -y build-essential cmake git ninja-build libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev libxrender-dev libwebkit2gtk-4.1-dev libgtk-3-dev
   ```

2. Configure the build:

   ```bash
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   ```

3. Build the plugins:

   ```bash
   cmake --build build --target Magnetic_VST3 Magnetic_CLAP Magnetic_Standalone
   ```

   Result: `MAGNETIC.vst3`, `MAGNETIC.clap` and the `MAGNETIC` program. To run them, the user's system needs `libwebkit2gtk-4.1-0`.

## Tests

The tests use the same code as the plugin, so they can be run on every system. Add `-DMAGNETIC_TESTS=ON` when you configure. For example, on Linux:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMAGNETIC_TESTS=ON
```

```bash
cmake --build build --target magnetic_engine_tests magnetic_plugin_tests
```

```bash
ctest --test-dir build -C Release --output-on-failure
```

- **Engine tests** take about 3 minutes. They render audio with the real engine and check:
  - every one of the 332 parameters, at minimum and at maximum;
  - sequencer timing, tempo changes, swing and STOP/START;
  - DAW sync, MIDI pads and sample rates.

  The report is written to `build/engine-test-report.md`.
- **Plugin tests** take about 15 seconds. They drive the real plugin class and check:
  - parameters, transport and the DAW play head;
  - MIDI, automation, and saving and restoring state;
  - the GUI message handler, and thread safety.

  The report is written to `build/plugin-test-report.md`.

The GUI test needs Node.js 18 or newer. It runs the real interface in Chromium with the same message bridge the plugin uses. It moves every control and records what each one sends, and checks:
- START/STOP;
- typing a tempo (including invalid input);
- the DAW tempo lock;
- the SEQ and FX windows;
- the layout at 6 window sizes.

```bash
npm install --no-save playwright
```

```bash
npx playwright install --with-deps chromium
```

```bash
node tests/gui/gui_test.js build/gui-test build/index.ascii.html
```

Feed the messages the GUI test recorded back into the plugin. This closes the chain from GUI control to parameter:

```bash
build/magnetic_plugin_tests_artefacts/Release/magnetic_plugin_tests build/plugin-test-report.md build/gui-test/gui-messages.json
```

Combine everything into `docs/TEST_REPORT.md`. The per-control table there lists, for every control: what you operate, which parameter it sets, and what was heard:

```bash
python3 tests/make_report.py build
```

pluginval (from github.com/Tracktion/pluginval/releases):

```bash
pluginval --strictness-level 8 --validate-in-process build/Magnetic_artefacts/Release/VST3/MAGNETIC.vst3
```

GitHub Actions (`.github/workflows/build.yml`) does all of this on every push:
- builds on all three systems;
- runs the engine and plugin tests on each;
- runs the GUI test on Linux;
- runs pluginval on all three systems, and auval on macOS.

The reports and screenshots are attached to the run as `test-reports-<system>`.

## Changing the interface or a parameter

- `ui/index.html` is the whole interface. It also runs in a browser as a Web Audio prototype: open the file directly.
- After adding or changing a control, regenerate the parameter table and the default state:

  ```bash
  node tools/gen_params.js
  ```

- The metal and wood textures are generated reproducibly (needs `numpy` and `Pillow`):

  ```bash
  python3 tools/gen_textures.py
  ```
