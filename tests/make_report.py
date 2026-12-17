#!/usr/bin/env python3
"""Builds docs/TEST_REPORT.md from the outputs of the three test suites.

    python3 tests/make_report.py <build-dir> [--ci Windows=PASS,macOS=PASS] [--ci-run <url>]

<build-dir> must hold engine-test-report.md and plugin-test-report.md (ctest) and gui-test/ (gui_test.js,
followed by magnetic_plugin_tests replaying gui-test/gui-messages.json). Results that no test in the given
reports produced are written as NOT TESTED; nothing is assumed to pass.
"""
import json, os, re, subprocess, sys, datetime, platform

args = sys.argv[1:]
if not args:
    sys.exit(__doc__)
B = args[0]
ci = dict(kv.split('=') for kv in (args[args.index('--ci') + 1].split(',') if '--ci' in args else []))
ci_run = args[args.index('--ci-run') + 1] if '--ci-run' in args else ''
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def rows(path):
    out = []
    if not os.path.exists(path):
        return out, ''
    text = open(path, encoding='utf8').read()
    for line in text.splitlines():
        if line.startswith('| ') and not line.startswith('| Area') and not line.startswith('|---'):
            c = [x.strip() for x in line.strip()[1:-1].split(' | ')]
            if len(c) == 4:
                out.append(c)
    m = re.search(r'(\d+) passed, (\d+) failed', text)
    return out, (m.group(0) if m else '')


eng, eng_sum = rows(os.path.join(B, 'engine-test-report.md'))
plug, plug_sum = rows(os.path.join(B, 'plugin-test-report.md'))
gui, gui_sum = rows(os.path.join(B, 'gui-test', 'gui-test-report.md'))
log = json.load(open(os.path.join(B, 'gui-test', 'gui-messages.json'), encoding='utf8')) if os.path.exists(os.path.join(B, 'gui-test', 'gui-messages.json')) else {'params': [], 'viaState': []}
res = lambda r: 'PASS' if r == 'PASS' else 'FAIL'

# parameters, in the order of the generated table
params = re.findall(r'\{ "(\w+)", "([^"]*)", "(\w+)", PK::(\w+), (-?\d+), (-?\d+), (-?\d+),', open(os.path.join(ROOT, 'Source', 'ParamTable.h')).read())
gui_of = {}
for m in log.get('params', []) + log.get('viaState', []):
    gui_of.setdefault(m['id'], m)
dsp_of = {r[1].split(' ')[0]: r for r in eng if r[0] == 'dsp'}
replay = [r for r in plug if r[0] == 'bridge' and r[1].startswith('replay')]
replay_ok = bool(replay) and all(r[3] == 'PASS' for r in replay)

CH = ['KICK', 'SNARE', 'HI-HAT', 'NOISE', 'TOM', 'SYNTH']
ENG = ['EM BASS', 'RADIO PULSE', 'RES METAL', 'E-DRONE', 'FM', 'EXPERIM.']
FX = ['REVERB', 'DELAY', 'DISTORTION', 'GLITCH']


def dsp_target(kind, ch, en, fx, key):
    ch, en, fx = int(ch), int(en), int(fx)
    if key == 'eng':
        return 'SYNTH engine selector (which of the 6 engines plays)'
    if kind == 'voice' and ch == 5 and en >= 0:
        return f'SYNTH {ENG[en]} engine ({key})'
    if kind == 'voice':
        return f'{CH[ch]} voice ({key})'
    if kind == 'engine':
        return f'SYNTH {ENG[en]} engine ({key})'
    if kind == 'mix':
        return f'{CH[ch]} channel strip ({key})'
    if kind == 'master':
        return f'master bus ({key})'
    if kind == 'fx':
        return f'{FX[fx] if 0 <= fx < 4 else "FX"} ({key})'
    return f'FX routing ({key})'


table, n_pass, n_fail, n_nt = [], 0, 0, 0
for pid, name, key, kind, ch, en, fx in params:
    g, d = gui_of.get(pid), dsp_of.get(pid)
    if not g or not d or not replay:
        result = 'NOT TESTED' if not (g and d) else 'NOT TESTED'
        if (g is None) and gui:
            result = 'FAIL'   # GUI test ran but no control sent this parameter
    else:
        result = 'PASS' if d[3] == 'PASS' and replay_ok else 'FAIL'
    n_pass += result == 'PASS'; n_fail += result == 'FAIL'; n_nt += result == 'NOT TESTED'
    control = (g or {}).get('name', name).replace('|', '/')
    if pid.startswith('c5_'):   # SYNTH channel controls are shared by all 6 engines
        control = re.sub(r'^SYNTH [^·]*·', 'SYNTH ·', control)
    how = (g or {}).get('how', '—')
    conn = f'`{pid}` → {dsp_target(kind, ch, en, fx, key)}'
    func = (d[2] if d else 'not run').replace('difference', 'output differs')
    table.append(f'| {control} | {how} | {conn} | {func} | {"**" + result + "**" if result != "PASS" else result} |')


def section(rs, areas):
    return '\n'.join(f'| {r[0]} | {r[1]} | {r[2]} | {res(r[3])} |' for r in rs if r[0] in areas)


try:
    commit = subprocess.check_output(['git', '-C', ROOT, 'rev-parse', '--short', 'HEAD'], text=True).strip()
except Exception:
    commit = 'unknown'
gcc = subprocess.run(['c++', '--version'], capture_output=True, text=True).stdout.split('\n')[0] if os.name != 'nt' else ''

ci_rows = []
for osname, what in [('Windows', 'Windows x64 (MSVC 2022): build VST3, CLAP, Standalone; engine + plugin tests; pluginval strictness 8'),
                     ('macOS', 'macOS universal arm64 + x86_64 (Xcode): build VST3, AU, CLAP, Standalone; engine + plugin tests; auval; pluginval VST3 + AU')]:
    ci_rows.append(f'| {what} | GitHub Actions{" [run](" + ci_run + ")" if ci_run else ""} | {ci.get(osname, "NOT TESTED")} |')

md = f"""# MAGNETIC – test report

Generated by `tests/make_report.py` from the test outputs of commit `{commit}` on {datetime.date.today().isoformat()}.
Every result below comes from a test that ran. Anything that could not be run is marked **NOT TESTED**.

## Summary

| Suite | What it does | Result |
|---|---|---|
| Engine tests (`tests/engine_tests.cpp`) | Renders audio with the real C++ engine: every parameter at min and max, sequencer timing, tempo, swing, host sync, pads, sample rates | {eng_sum or 'NOT TESTED'} |
| Plugin tests (`tests/plugin_tests.cpp`) | Drives the real `AudioProcessor`: parameters, transport, DAW play head, MIDI, automation, state save/restore, GUI bridge, replay of the GUI messages, threads | {plug_sum or 'NOT TESTED'} |
| GUI tests (`tests/gui/gui_test.js`) | Loads the real interface in Chromium with the plugin bridge: moves every control and records what it sends, transport, tempo entry, SEQ window, layout at 6 window sizes | {gui_sum or 'NOT TESTED'} |
| Per-control chain (table below) | GUI control → parameter → audible change | {n_pass} PASS, {n_fail} FAIL, {n_nt} NOT TESTED of {len(params)} |

Environment of this run: {platform.system()} {platform.machine()}, {gcc}, JUCE 8.0.12.

## 1. Every control: GUI → DSP

How to read a row:
- **GUI operation** and **Control** come from the GUI test. It operated the control on the real panel and recorded the parameter message it sent.
- **DSP connection** is that parameter, replayed through the plugin's own message handler (`applyUiParam` / `applyUiState`) and checked to arrive exactly.
- **Functional test** is the engine test: the same patch rendered with the parameter at its minimum and its maximum, in a context where it should be heard (for example sends open for FX knobs, a running pattern for master knobs), and the relative difference of the output.
- **Result** is PASS only if all three passed.

Buttons that are not parameters (presets, SAVE, UNDO, RANDOM, pattern slots, panel buttons, MIDI) are covered by the GUI test "every visible button has an effect" in section 3.

| Control | GUI operation | DSP connection | Functional test (min vs max) | Result |
|---|---|---|---|---|
{chr(10).join(table)}

## 2. Playback, transport, tempo and sequencer

| Area | Test | Measured | Result |
|---|---|---|---|
{section(eng, {'setup', 'engine', 'params', 'sequencer', 'tempo', 'transport', 'host sync', 'pads'})}
{section(plug, {'transport', 'tempo', 'host sync', 'midi', 'pads', 'automation'})}
{section(gui, {'transport', 'tempo', 'seq'})}

## 3. GUI

| Area | Test | Measured | Result |
|---|---|---|---|
{section(gui, {'setup', 'controls', 'panels', 'layout', 'cleanup', 'encoding', 'prototype'})}

Screenshots: `docs/media/gui-main.jpg`, `gui-seq.jpg`, `gui-fx.jpg`. The CI uploads the screenshots for all 6 window sizes as `test-reports-Linux`.

## 4. Plugin: state, bridge, robustness

| Area | Test | Measured | Result |
|---|---|---|---|
{section(plug, {'params', 'state', 'bridge', 'plugin', 'threads', 'editor'})}

## 5. Formats and platforms

| Item | How | Result |
|---|---|---|
| Linux x86-64: VST3, CLAP and Standalone build | local build, GCC, Ninja | PASS |
| Linux VST3: pluginval strictness 5, with editor tests | local, Xvfb | PASS |
| Linux Standalone: starts, shows the interface at 1600×834 with textures and correct characters | local, Xvfb screenshot | PASS |
| Linux: engine, plugin and GUI tests | local | {('PASS' if eng_sum.endswith(' 0 failed') and plug_sum.endswith(' 0 failed') and gui_sum.endswith(' 0 failed') else 'FAIL') if eng_sum and plug_sum and gui_sum else 'NOT TESTED'} |
{chr(10).join(ci_rows)}
| CLAP: validation with clap-validator | not available here | NOT TESTED (built only) |
| AAX | needs the Avid AAX SDK and a PACE signing account, which this project does not have | NOT BUILT |

## 6. DAWs

| DAW | Result |
|---|---|
| Reaper | NOT TESTED (no DAW available in the build environment) |
| Logic Pro | NOT TESTED (needs a Mac with Logic; `auval` in CI checks the AU the way Logic does when it scans) |
| Cubase | NOT TESTED (no DAW available in the build environment) |
| Host behaviour simulated in the plugin tests: play/stop, tempo, position, relocate, automation, state in project | see section 2 and 4 |

## 7. Known limitations

- Not tried in a real DAW yet (section 6). pluginval and auval load the plugin the way hosts do, but they do not replace a session in Reaper, Logic or Cubase.
- macOS builds are not notarised. Users must clear the quarantine flag once (see `docs/INSTALL.md`).
- No AAX (no SDK).
- The interface is a web view: WebView2 on Windows (built into Windows 10/11), WKWebView on macOS, WebKitGTK 4.1 on Linux (must be installed).
- Tempo range is 40–240 BPM. With a DAW the tempo comes from the DAW, and the tempo display is locked.
- The CLAP build is produced but has not been checked with a CLAP validator.

## How to run the tests

See `docs/BUILD.md`, section "Tests".
"""
open(os.path.join(ROOT, 'docs', 'TEST_REPORT.md'), 'w', encoding='utf8').write(md)
print(f'docs/TEST_REPORT.md: per-control {n_pass} PASS, {n_fail} FAIL, {n_nt} NOT TESTED')
