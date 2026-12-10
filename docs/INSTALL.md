# MAGNETIC – installation

## Windows
- `MAGNETIC.vst3` → `C:\Program Files\Common Files\VST3\`
- `MAGNETIC.clap` → `C:\Program Files\Common Files\CLAP\`
- `MAGNETIC.exe` is the standalone app (no DAW needed).
- Needs the Microsoft Edge WebView2 Runtime, which Windows 10/11 already include.

## macOS (Apple Silicon and Intel)
- `MAGNETIC.vst3` → `~/Library/Audio/Plug-Ins/VST3/`
- `MAGNETIC.component` (AU, Logic / GarageBand) → `~/Library/Audio/Plug-Ins/Components/`
- `MAGNETIC.clap` → `~/Library/Audio/Plug-Ins/CLAP/`
- `MAGNETIC.app` is the standalone app.

The builds are not notarised by Apple yet, so macOS blocks them the first time.
Run this once in Terminal (adjust the paths if you put the files elsewhere):

```bash
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/MAGNETIC.vst3 ~/Library/Audio/Plug-Ins/Components/MAGNETIC.component ~/Library/Audio/Plug-Ins/CLAP/MAGNETIC.clap
```

Logic: restart Logic after copying the AU (or run `killall -9 AudioComponentRegistrar`).

## Linux (x86-64)
- `MAGNETIC.vst3` → `~/.vst3/`
- `MAGNETIC.clap` → `~/.clap/`
- `MAGNETIC` is the standalone app.
- The interface needs WebKitGTK: `sudo apt install libwebkit2gtk-4.1-0` (Debian/Ubuntu), `sudo dnf install webkit2gtk4.1` (Fedora).

---

# Instalacija (srpski)

- **Windows:** `MAGNETIC.vst3` u `C:\Program Files\Common Files\VST3\`, `MAGNETIC.clap` u `C:\Program Files\Common Files\CLAP\`. `MAGNETIC.exe` radi i bez DAW-a.
- **macOS:** `MAGNETIC.vst3` u `~/Library/Audio/Plug-Ins/VST3/`, `MAGNETIC.component` (AU za Logic) u `~/Library/Audio/Plug-Ins/Components/`, `MAGNETIC.clap` u `~/Library/Audio/Plug-Ins/CLAP/`. Prvi put pokreni gornju `xattr` komandu u Terminalu, jer plugin još nije potpisan kod Apple-a.
- **Linux:** `MAGNETIC.vst3` u `~/.vst3/`, `MAGNETIC.clap` u `~/.clap/`. Potreban je paket `libwebkit2gtk-4.1-0`.
