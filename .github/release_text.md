Lustre TX is a mastering saturation plugin (VST3 and CLAP) that adds subtle, dense harmonics rather than obvious distortion.

### New in 3.4.0

The sound and the latency are the same as in 3.3.1. This version fixes the level when a host automates **Input** and **Output** together with **Auto Gain** on: the order in which the host sent the two changes could move Output twice, for example 6 dB too loud or too quiet after a 6 dB move. When both change together, the Output you automated now counts.

If you automate both trims, still turn Auto Gain off: with it on, Output can follow Input where only Input changes, and a bounce can then differ from playback. With it off, use slow ramps for opposite moves. More in the [wiki](https://github.com/Sengarion/LustreTX/wiki/Controls).

### Downloads

| File | For |
|---|---|
| `Lustre-TX-3.4.0-macOS-Apple-silicon.zip` | Macs with an M1 chip or newer, macOS 11 or later |
| `Lustre-TX-3.4.0-macOS-Intel.zip` | Intel Macs, macOS 11 or later |
| `Lustre-TX-3.4.0-Windows-x64.zip` | Windows 10 and 11, 64-bit |
| `Lustre-TX-3.4.0-Windows-arm64.zip` | Windows 11 on ARM, for hosts that run natively on ARM (other hosts there need the x64 version) |
| `Lustre-TX-3.4.0-Linux-x64.zip` | 64-bit PCs with Ubuntu 22.04 or a distribution at least as new (glibc 2.35) |
| `Lustre-TX-3.4.0-Linux-arm64.zip` | The same for 64-bit ARM |

### Install

Unzip, close your host, copy the plugin you want and scan again:

| | VST3 | CLAP |
|---|---|---|
| macOS | `~/Library/Audio/Plug-Ins/VST3` | `~/Library/Audio/Plug-Ins/CLAP` |
| Windows | `C:\Program Files\Common Files\VST3` | `C:\Program Files\Common Files\CLAP` |
| Linux | `~/.vst3` | `~/.clap` |

**macOS:** the plugins are not notarised by Apple, so macOS blocks them at first. If you trust this download, run this once after copying (leave out the one you didn't install):

```bash
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"Lustre TX.vst3" ~/Library/Audio/Plug-Ins/CLAP/"Lustre TX.clap"
```

### Good to know

- Latency is 76 ms at 48 kHz and is reported to the host. It is meant for mixing and mastering, not for playing live through it.
- The automatic tests pass on all six versions. In a real host it has only been used on macOS so far, so reports from Windows and Linux are welcome.
- How it works, with the full math: see the [wiki](https://github.com/Sengarion/LustreTX/wiki).

Free software under the [GNU Affero General Public License, version 3](https://github.com/Sengarion/LustreTX/blob/main/LICENSE), without any warranty.
