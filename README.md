# Eburklang TX

A mastering saturation plugin for macOS, Windows and Linux (VST3 and CLAP), built with [JUCE](https://juce.com). It adds subtle, dense harmonics rather than obvious distortion.

![Eburklang TX](docs/screenshot.png)

## What it does

- **Red** saturates the high-mids and highs: presence and air. It also lifts the air gently (up to 1.5 dB).
- **Blue** saturates the lows and low-mids: warmth and weight. It also lifts the low end gently (up to 1.5 dB).
- **Cashmere In** steps through off, Red, Blue and both together (purple).
- **Drive** adds harmonics to the colours and sets how hard Crystal Drive works.
- **Crystal Drive** is a gentle, slightly asymmetric soft clip at the end of the chain.
- **Depth** keeps Red's colour in quiet passages and adds air to the highs (works while Red is on).
- **Bias Memory** lets loud bass hold back the 2nd harmonic for about a second.
- **Tolerance** gives left and right small, fixed differences, like two real channels.
- **Auto Gain** and **Match** keep the level steady, so you judge the colour and not the volume.
- **Calibration**, **Blend**, **Mono** and 2x / 4x / 8x **oversampling** (4x by default).
- **Harmonics drawer**: a tab at the bottom edge opens a live view of the clean signal and of what the plugin adds, and a table with the integrated loudness (LUFS) and true peak of input and output.
- The window can be resized from 60 % to 200 %.

Latency is 3653 samples at 48 kHz (76 ms) and is reported to the host. It is meant for mixing and mastering, not for playing live through it. The wiki explains [why it stays this high](https://github.com/Sengarion/EburklangTX/wiki/Oversampling-and-latency#why-the-latency-stays-this-high).

## Download and install

Ready-made plugins for macOS, Windows and Linux are on the [releases page](https://github.com/Sengarion/EburklangTX/releases), with instructions for each system.

## Formerly Lustre TX

Eburklang TX was called Lustre TX, and Orlume TX in version 3.4.2 only. It is the same plugin under a new name: projects saved with either open with
Eburklang TX, with their settings. Remove the old files when you upgrade. [Details and steps](docs/BRAND_MIGRATION.md).

## Build

You need CMake 3.22 or later. CMake downloads JUCE 9.0.5 and clap-juce-extensions the first time. The plugins end up in `build/EburklangTX_artefacts/Release/VST3` and `.../CLAP`. Nothing is installed automatically.

**macOS** (11 or later, with Xcode and Ninja):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

If your host refuses the VST3, sign it again after building, because the build adds a file after signing:

```bash
codesign --force --deep --sign - "build/EburklangTX_artefacts/Release/VST3/Eburklang TX.vst3"
```

**Linux** (with Ninja and GCC): the same two commands. The packages JUCE needs on Ubuntu are listed in [build.yml](.github/workflows/build.yml).

**Windows** (Visual Studio with the Clang tools; the Microsoft compiler itself won't work; on ARM, use `-A ARM64`):

```bash
cmake -S . -B build -A x64 -T ClangCL
cmake --build build --config Release
```

The Intel Mac, Windows (x64 and ARM) and Linux (x64 and ARM) versions are built and tested on GitHub's machines, the Apple silicon version on a Mac. In a real host it has only been used on macOS so far.

### Tests

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DEBURKLANGTX_BUILD_TOOLS=ON
cmake --build build
ctest --test-dir build -j 4
```

On Windows, configure as above and add `--config Release` to the build and `-C Release` to `ctest`.

## Graphics

The knobs, buttons and panel were rendered with Blender from `Tools/ui/render_assets.py`.

## The name

*Ebur* comes from the Eburones, the ancient people of the region around Tongeren in Belgium, where the developer has his roots. *Klang* is German for
sound: he now lives near Mount Rigi, in German-speaking Switzerland. **Belgian roots. Swiss precision.**

## AI tools

Eburklang TX is a human-supervised collaboration with AI tools. Most of the work was done with Claude (Anthropic), supported by GPT (OpenAI),
which did reviews and assessments, and Gemini (Google), which gave occasional assessments and help with the signal processing.
The decisions about sound, design and releases are the developer's.

## Licence

Copyright (C) 2026 Holtackers Audio

Eburklang TX is free software under the [GNU Affero General Public License, version 3](LICENSE). It comes without any warranty. JUCE is used under the same licence. The other libraries and their licences are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Trademarks

Eburklang TX is an independent project. It is not affiliated with, endorsed by or connected to any other maker of audio equipment or plugins. All trademarks belong to their owners. VST is a registered trademark of Steinberg Media Technologies GmbH.
