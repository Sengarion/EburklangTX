Eburklang TX is a mastering saturation plugin (VST3 and CLAP) that adds subtle, dense harmonics rather than obvious distortion.

### New in 3.4.5

**Moving Red, Blue or Drive now sounds the same at every block size.** While Red, Blue or Drive moved, the result depended slightly on your host's block size, most of all with Blue. A bounce could therefore differ a little from playback. In the CLAP the difference between block sizes is now -135 dBFS or less (with Match off: Match averages once per block, so a small difference remains). The VST3 glides the same way, but still takes changes once per block.

With nothing automated, the sound is the same as in 3.4.4. The one exception: with Bias Memory on and an unusual block size, there is a tiny difference (-93 dBFS or less), mostly while the memory charges up.

**The name:** the plugin was called Lustre TX up to 3.4.1, and Orlume TX in 3.4.2. Hosts see all of them as the same plugin, so projects saved with the old names open with Eburklang TX, with their settings.

**Upgrading:** don't keep an older one installed. Close your host, delete `Lustre TX.vst3`, `Lustre TX.clap`, `Orlume TX.vst3` and `Orlume TX.clap` (whichever are there, only these four) from the folders below, copy the new files, and let your host scan again. [Details](https://github.com/Sengarion/EburklangTX/blob/main/docs/BRAND_MIGRATION.md).

### Downloads

| File | For |
|---|---|
| `EburklangTX-3.4.5-macOS-Apple-silicon.zip` | Macs with an M1 chip or newer, macOS 11 or later |
| `EburklangTX-3.4.5-macOS-Intel.zip` | Intel Macs, macOS 11 or later |
| `EburklangTX-3.4.5-Windows-x64.zip` | Windows 10 and 11, 64-bit |
| `EburklangTX-3.4.5-Windows-arm64.zip` | Windows 11 on ARM, for hosts that run natively on ARM (other hosts there need the x64 version) |
| `EburklangTX-3.4.5-Linux-x64.zip` | 64-bit PCs with Ubuntu 22.04 or a distribution at least as new (glibc 2.35) |
| `EburklangTX-3.4.5-Linux-arm64.zip` | The same for 64-bit ARM |

### Install

Unzip, close your host, copy the plugin you want and scan again:

| | VST3 | CLAP |
|---|---|---|
| macOS | `~/Library/Audio/Plug-Ins/VST3` | `~/Library/Audio/Plug-Ins/CLAP` |
| Windows | `C:\Program Files\Common Files\VST3` | `C:\Program Files\Common Files\CLAP` |
| Linux | `~/.vst3` | `~/.clap` |

**macOS:** the plugins are not notarised by Apple, so macOS blocks them at first. If you trust this download, run this once after copying (leave out the one you didn't install):

```bash
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"Eburklang TX.vst3" ~/Library/Audio/Plug-Ins/CLAP/"Eburklang TX.clap"
```

### Good to know

- Latency is 76 ms at 48 kHz and is reported to the host. It is meant for mixing and mastering, not for playing live through it.
- The automatic tests pass on all six versions. In a real host it has only been used on macOS so far, so reports from Windows and Linux are welcome.
- How it works, with the full math: see the [wiki](https://github.com/Sengarion/EburklangTX/wiki).

Free software under the [GNU Affero General Public License, version 3](https://github.com/Sengarion/EburklangTX/blob/main/LICENSE), without any warranty.
