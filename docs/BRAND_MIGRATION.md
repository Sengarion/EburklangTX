# From Lustre TX to Eburklang TX

On 31 December 2026 the Lustre plugins were renamed to **Eburklang**, by Holtackers Audio. Eburklang TX is the plugin that was
published as Lustre TX: same sound, same controls, same saved settings. Version 3.4.2 was released for a few hours as Orlume TX;
if you installed it, remove its files too before installing.

| | Before | Now |
|---|---|---|
| Name | Lustre TX (version 3.4.2: Orlume TX) | Eburklang TX |
| Last / first version | 3.4.2 | 3.4.3 |
| Files (up to 3.4.1) | `Lustre TX.vst3`, `Lustre TX.clap` | `Eburklang TX.vst3`, `Eburklang TX.clap` |
| Files (3.4.2) | `Orlume TX.vst3`, `Orlume TX.clap` | `Eburklang TX.vst3`, `Eburklang TX.clap` |
| Repository | Sengarion/LustreTX, then Sengarion/OrlumeTX | [Sengarion/EburklangTX](https://github.com/Sengarion/EburklangTX) |

The maker was and is "Holtackers Audio".

## What keeps the former name, and why

Hosts store these in every project. If one changed, projects saved with an earlier version would no longer find the plugin or its settings.
They stay for good (`CMakeLists.txt`, `Source/PluginProcessor.cpp`).

| Identifier | Value | Used for |
|---|---|---|
| VST3 processor ID | `ABCDEF01 9182FAEB 486C7461 4C737478` | finding the plugin in VST3 projects |
| VST3 controller ID | `ABCDEF01 1234ABCD 486C7461 4C737478` | its settings and interface |
| Manufacturer and plugin code | `Hlta`, `Lstx` | JUCE makes both VST3 IDs from them |
| CLAP ID | `ch.holtackers.lustretx` | finding the plugin in CLAP projects |
| Bundle ID | `ch.holtackers.lustretx` | macOS |
| Root tag of the saved state | `LustreTX` | recognising saved settings |

Parameter IDs, their order, ranges, choices and automation are unchanged, and none of them contains the name.
The CMake options are now `EBURKLANGTX_...` instead of `LUSTRE_...`. The development build, "Eburklang TX v3 Dev", keeps its own code `LtxD` and ID `ch.holtackers.lustretx.v3dev`, so it never stands in for the released plugin.

## Saved projects

- Projects saved with Lustre TX or Orlume TX open with Eburklang TX, with the same settings and automation. The identifiers above are the same, so it
  works in both directions: Lustre TX 3.4.1 and Orlume TX 3.4.2 also read what Eburklang TX 3.4.3 saves.
- The plugin keeps nothing outside the project: no settings folder, no preset folder, no registry entries. There is nothing to move.
  Presets saved by your host belong to the plugin's ID and stay with it. Some hosts file them under the plugin's *name*
  instead; there, load them once from the old name's list.

## Upgrading

Don't keep two names installed. They have the same IDs, so a host may load any one of them.

1. Close your host.
2. Delete `Lustre TX.vst3`, `Lustre TX.clap`, `Orlume TX.vst3` and `Orlume TX.clap` (whichever are there), only these four, from the
   folders below.
3. Copy `Eburklang TX.vst3` or `Eburklang TX.clap` there.
4. Start your host. If it shows the old name or misses the plugin, let it scan everything again (REAPER: Preferences > Plug-ins >
   VST or CLAP > Clear cache and re-scan).

| | VST3 | CLAP |
|---|---|---|
| macOS | `~/Library/Audio/Plug-Ins/VST3` | `~/Library/Audio/Plug-Ins/CLAP` |
| Windows | `C:\Program Files\Common Files\VST3` | `C:\Program Files\Common Files\CLAP` |
| Linux | `~/.vst3` | `~/.clap` |

The downloads are plain archives without an installer, so nothing is removed for you.

## What was checked (macOS, Apple silicon, 31 December 2026)

| Check | Result |
|---|---|
| Unit tests | 19 of 19 passed |
| pluginval, strictness 10 | passed |
| clap-validator | 33 passed, 0 failed, 0 warnings |
| Compiled identifiers | read from the built plugins: VST3 processor and controller IDs, CLAP ID and bundle ID are the same as in the released versions |
| Sound, before and after the rename | bit-identical in 64 renders (44.1 to 192 kHz, mono and stereo, automation, bypass), compared with the released Orlume TX 3.4.2 |
| Saved states | settings saved by Lustre TX 3.4.1 load with every parameter as it was, and the other way round; five states saved by it are a permanent test |
| Projects | REAPER 7.86 projects with automation and a bypassed plugin, saved with Lustre TX 3.4.1 and with Orlume TX 3.4.2, opened with only the renamed plugins available: VST3 and CLAP load, with the same parameters, automation, bypass and latency as with the old plugin |
| Panel | the name, the space it takes in the header, and the version changed; nothing overlaps or is cut off, at the smallest, default and largest size |

## Known limitations

- A plugin slot saved in REAPER keeps the label it was saved with, so an old project may go on showing the former name there. The plugin's own panel shows the new one.
- Old projects were opened in REAPER on macOS only. Windows and Linux builds are compiled, tested and validated by GitHub Actions, not opened in a DAW.
