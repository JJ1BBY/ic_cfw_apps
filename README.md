# ic_cfw_apps

Our own apps (modules) for the Icom IC-705 and IC-7300, and the tools with which **each user builds,
from their own original firmware**, the modified firmware update file (DAT) that runs them.

日本語：[README.ja.md](README.ja.md)

This project is not affiliated with Icom Inc. It contains no Icom firmware ([NOTICE.md](NOTICE.md)).

## Notice: laws and procedures

- Writing a modified firmware to a radio and using apps with transmitting functions on it requires an
  application to change your radio station's licence (in Japan, a 変更申請).
- Whether and how the relevant laws and regulations apply, including when you add functions of your own,
  is for each user to judge and act on.
- That judgement and those procedures are outside the scope of this project. This project gives no
  advice on them and takes no responsibility for them.
- Run a modified firmware with the original firmware you obtained yourself, at your own risk, on your own
  radio or on the emulator. The emulator lets you try it without writing anything to a radio (section 7).
- On transmitting, read section 8.

## 1. What it does

A modified firmware has two "sides":

- the original side: Icom's firmware as it is;
- the modified side: the original program with a small resident part added (a loader for the apps).

While the radio runs the modified side, you choose apps from the SD card and run them. An app draws on
part or all of the radio's screen and uses the radio's receive audio and so on. You can go back to the
original side with a long press of POWER (section 6).

| App | Folder | IC-705 | IC-7300 | Transmits |
| --- | --- | --- | --- | --- |
| [FT8 / FT4](https://github.com/JJ1BBY/ic_cfw_apps/wiki/FT8#user-content-english) | `mods/ft8` | yes | yes (*) | yes (FT8/FT4 audio) |
| [ACARS RX List](https://github.com/JJ1BBY/ic_cfw_apps/wiki/ACARS#user-content-english) | `mods/acars` | yes | – | no |
| [Position display (GEOLOC)](https://github.com/JJ1BBY/ic_cfw_apps/wiki/GEOLOC#user-content-english) | `mods/geoloc` | yes | – | no |
| [APRS RX](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS#user-content-english) | `mods/aprs` | yes | – | yes (beacons) |
| [APRS IGATE](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS#user-content-english) | `mods/aprsigate` | yes | – | no |
| [APRS MSG](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS#user-content-english) | `mods/aprsmsg` | yes | – | yes (messages, beacons) |
| [APRS PLUS](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS#user-content-english) | `mods/aprsplus` | yes | – | yes (beacons, messages) |
| [METEOR (meteor showers)](https://github.com/JJ1BBY/ic_cfw_apps/wiki/METEOR#user-content-english) | `mods/meteor` | yes | yes (*) | no |
| [MSK144 RX](https://github.com/JJ1BBY/ic_cfw_apps/wiki/MSK144#user-content-english) | `mods/msk144` | yes | yes | no |
| [MAHJONG (four-player mahjong)](https://github.com/JJ1BBY/ic_cfw_apps/wiki/MAHJONG#user-content-english) | `mods/mahjong` | yes | yes (*) | yes (the table's lines, DV or FM) |
| SDK examples | `mods/examples/*` | yes | – | depends on the example |

An app's name links to its Wiki page. Screens and how to use each app: see the [Wiki](https://github.com/JJ1BBY/ic_cfw_apps/wiki) (in English and Japanese; the screens were taken in the IC-705 emulator).

- The four APRS apps and MAHJONG's FM table use a shared part, `AFSK.ICL` (`libs/afsk`). It is built
  with the modules.
- App files (`.ICM`) have one format for every radio. MAHJONG, MSK144 and METEOR built for the
  IC-705 run on the IC-7300 as they are.
- FT8 has a file for each radio (the IC-7300 has fewer floating-point registers). For the IC-7300,
  build it with the IC-7300's stock DAT.
- (*) On the IC-7300:
  - FT8: the IC-7300 also shows the [FT8] button at the top right of the mode list (above the return
    button). It loads the preset "2: FT8" (with DATA off: USB), starts FT8 and closes the list; pressed
    again, it stops FT8 and loads the preset that was in use before. Starting from the launcher does the
    same. The IC-7300's presets (MENU page 2, PRESET) were added by a firmware update and are not in its
    instruction manual. Set the frequency yourself.
  - MAHJONG: the IC-7300 has no DV, so the table is FM only (the menu says FM TABLE). The call sign is the
    radio's SET > Display > Call sign; when that is empty, `call=` in `MAHJONG.SET`.
  - METEOR: the IC-7300 has no GPS; the position comes from the app's settings (latitude, longitude).
- AICW is not in this repository.
- Versions: the IC-705's Japanese 1.40 and the IC-7300's 1.43. Other versions are not built (the tool
  stops).

## 2. What you need

### PC

- Windows 11 (no other OS tried).
- Python 3.14 (tried with 3.14.3).
- Arm GNU Toolchain (`arm-none-eabi-gcc`, tried with 14.3.Rel1), on the PATH.
- A clone of the public emulator [ic705-emulator](https://github.com/JJ1BBY/ic705-emulator). It is used
  for the IC-7300's update file, the LZSS, the SD card image and the emulator itself. Put it beside this
  repository (`..\ic705-emulator`) or set the environment variable `IC_EMULATOR` to its folder.

```powershell
git clone https://github.com/JJ1BBY/ic705-emulator ..\ic705-emulator
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt -r ..\ic705-emulator\requirements.txt
```

### Your own original firmware

Get it from Icom's web site yourself, under its terms. It is not in this repository.

| Radio | What to prepare | Where (example) |
| --- | --- | --- |
| IC-705 | **A plain DAT**: the original update file (`705J140.dat`) with the obfuscation removed from its three regions (main, part_a, part_b). The layout and lengths are those of the update file | `work\firmware\705J140.plain.dat` |
| IC-7300 | The original update file itself (`7300_143.dat`). It is not obfuscated and is used as it is | `work\firmware\7300_143.dat` |

**How to remove the IC-705's obfuscation, and any tool for it, are outside the scope of this project.**
They are not in this repository, and questions about them are not answered. Do not write about or attach
the method, the firmware or anything made from it in Issues or Pull Requests.

To check that the IC-705 file you prepared has the right form (the program and the parts decompress):

```powershell
.venv\Scripts\python -m tools.ic705mod check-plain work\firmware\705J140.plain.dat
```

## 3. Build

### IC-705

List the apps with `--mod`. `--split --sd` makes the resident part and the app files for the SD card.

```powershell
.venv\Scripts\python -m tools.ic705mod build --dat work\firmware\705J140.plain.dat --mod mods\ft8 --mod mods\geoloc --mod mods\acars --mod mods\mahjong --mod mods\meteor --mod mods\msk144 --split --sd --out work\out\705
```

Outputs (`work\out\705\`):

| File | What it is |
| --- | --- |
| `MODS\` | the app files (`*.ICM`), the shared part (`AFSK.ICL`), the list (`LIST.TXT`) |
| `mod.plain.dat` | the modified DAT, plain (finished in section 4) |
| `flash_b.bin`, `part_a.img` | images for the emulator (section 7) |
| `report.json` | sizes, the permissions used and so on |

- Change an app's settings with `--set <app id>.<name>=<value>` (e.g. `--set org.ic705cleanroom.ft8.qso=true`).
  The names and meanings are in each app's `module.toml`, `[[settings]]`.
- A signing key (`work\keys\module.key`) is made at the first build. The modified DAT and the app files
  are tied together by it. **Do not give the key to anyone.** With a new key, app files made before are
  not loaded.
- With `--cfw A`, the radio's version display shows e.g. "CFW 1.40A".

### IC-7300

```powershell
.venv\Scripts\python -m tools.ic705mod build --dat work\firmware\7300_143.dat --mod mods\ft8 --mod mods\mahjong --mod mods\meteor --mod mods\msk144 --split --sd --out work\out\7300
```

Outputs (`work\out\7300\`): `MODS\`, `mod.dat` (the modified DAT, ready for the radio), `flash_a.bin`
(for the emulator), `report.json`.

### Checks before writing (optional)

An IC-705 build can be checked in the emulator, from start-up to each app's tests, before it is written
(an initialised EEPROM is needed, section 7). Build the PC tools for the FT8 tests once first:

```powershell
.venv\Scripts\python -m tools.ft8host.build
.venv\Scripts\python -m tools.ic705mod verify --out work\out\705 --dat work\firmware\705J140.plain.dat --eeprom ..\ic705-emulator\work\eeprom_after_init.bin
```

For tests of apps that read data from the card, give the data, e.g.
`--card-file IC-705/FT8/CTY.BIN=work\out\CTY.BIN`.

## 4. Finish the DAT for the radio

### IC-705

1. Turn `mod.plain.dat` back into the form of an update file **by your own means** (the other direction
   of what you did in section 2). This project has no such means.
2. Have the tool write the MD5 fields of the file you turned back (to a new file name):

```powershell
.venv\Scripts\python -m tools.ic705mod finish work\out\705\mod.turned.dat work\out\705\705MOD.DAT
```

`finish` refuses a file that is still plain.

### IC-7300

`mod.dat` is used as it is.

## 5. Put it in the radio

**Before writing, read "Notice: laws and procedures" at the top.** Writing is at your own risk.

1. Use an SD card formatted in the radio.
2. Copy the modified DAT into the radio's folder on the card:
   - IC-705: the `IC-705\` folder (e.g. `IC-705\705MOD.DAT`);
   - IC-7300: the `IC-7300\` folder.
3. Copy the apps: the contents of the build's `MODS\` into the card's `IC-705\MODS\` (IC-7300:
   `IC-7300\MODS\`). After building a new modified DAT, replace `MODS\` with the same build's.
4. Put the data the apps use on the card ([docs/data.md](docs/data.md)).
5. **Check that the radio runs the original side**, then update with the modified DAT following the
   instruction manual's firmware update steps. The radio writes the side it is not running.
6. After the update the radio starts on the modified side; its version display shows "CFW".

**Important: always write a modified DAT, and an original DAT, from the original side.** The radio's
update always writes the side it is not running. Updating while the modified side runs overwrites the
side that holds the original firmware, and the original side is gone. The guard that stops updates from
the modified side is switched off for now. On the modified side, go back to the original side first
(section 6).

## 6. Go back to the original (long press of POWER)

While the modified side runs:

1. Switch the radio off.
2. Hold POWER while switching on, and let go about 3 seconds after the screen appears (let go within 30
   seconds of switching on: held longer, it is not taken as the key).
3. Switch on again: the radio starts on the other side (the original side).

- This has been checked on a radio (IC-705 and IC-7300). If it ever does not work: switch off,
  take the SD card out and switch on; no app is loaded, and only the radio and the resident part run.
- To return to the modified side, update with the modified DAT again from the original side (section 5).
  The boot loader (the program that picks a side at start-up) is the original one, and the original side
  has no long press, so there is no way to switch from the original side to the modified side: you need
  to update with the modified DAT again.

## 7. Run in the emulator

The public emulator ([ic705-emulator](https://github.com/JJ1BBY/ic705-emulator)) runs the apps without
writing to a radio. Run these commands in the emulator's folder (`..\ic705-emulator`); see its README.

### IC-705

1. Make the original flash image (from the plain DAT):

```powershell
.venv\Scripts\python -m tools.ic705mod flash work\firmware\705J140.plain.dat ..\ic705-emulator\work\705J140
```

2. In the emulator's folder, make an initialised EEPROM once (about 4 minutes):

```powershell
cd ..\ic705-emulator
.venv\Scripts\python -m emu_unicorn.run work\705J140\705J140.flash.bin --spi4 work\705J140\part_a.img --formatted-eeprom --steps 3600000000 --save-eeprom work\eeprom_after_init.bin
```

3. Put the apps and the shared part (`AFSK.ICL` too) on the SD card image, and the data of apps that
   use data:

```powershell
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img put ..\ic_cfw_apps\work\out\705\MODS IC-705
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img ls
```

The `MODS` folder is copied with its name: the card gets `IC-705\MODS\*.ICM`, `IC-705\MODS\AFSK.ICL`
and `IC-705\MODS\LIST.TXT`.

4. Open the window with the build's `flash_b.bin` (the image with the resident part on the modified
   side). In Settings, "SD card in the slot", choose `work\emu_gui_sd.img`:

```powershell
.venv\Scripts\python -m emu_unicorn.gui ..\ic_cfw_apps\work\out\705\flash_b.bin --spi4 ..\ic_cfw_apps\work\out\705\part_a.img --eeprom work\eeprom_after_init.bin
```

5. When it has started, a long press of QUICK shows the list of apps.

### IC-7300

1. Make the EEPROM with the original update file as the emulator's README, section "IC-7300", says.
2. Put the apps in the SD card image's `IC-7300` folder:

```powershell
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img put ..\ic_cfw_apps\work\out\7300\MODS IC-7300
```

3. Open the window with the build's `mod.dat`:

```powershell
.venv\Scripts\python -m emu_unicorn.gui ..\ic_cfw_apps\work\out\7300\mod.dat --eeprom work\ic7300\eeprom_after_init.bin
```

## 8. Transmitting

- To transmit with a modified firmware, **each station has to make its own application to change its
  licence** (the notice at the top).
- The apps that transmit (the table in section 1) follow these rules:
  - What they add is only the signal handed to the modulator (the baseband, such as audio), requests to
    the original transmit path to start and stop, and CW key up/down (to the original keyer).
  - They do not change the DSP firmware, the RF circuits' operation or settings (the frequency ranges
    that may be transmitted, the power limit, the modulation and its depth, the occupied bandwidth), or
    the original firmware's decision whether it may transmit.
  - Frequency and emission mode are changed only through the same ways as the radio's own controls,
    within the original ranges.
  - Automatic transmitting goes through the checks before transmitting (channel busy, another request,
    transmit inhibited), stops when done, and stops on a time limit.
- The build tool refuses apps that would change the transmit frequency ranges.

## 9. Data the apps use

Position tables, the aircraft table, the meteor shower table, maps and so on are not in this repository.
Why, and how to make them: [docs/data.md](docs/data.md) (in Japanese).

## 10. Licences

- SDK (`sdk/`) and resident part (`core/`): MIT (their `LICENSE`).
- Build tool (`tools/ic705mod`, `tools/ic705plain`, `tools/emulator.py`): GPL-2.0-only
  (`tools/ic705mod/LICENSE`), as it loads the public emulator's tools (GPL-2.0-only) from their own
  repository.
- Data tools (`tools/ft8cty`, `acars`, `geodata`, `meteor`, `aprsmap`, `mahjong`, `ft8host`): MIT
  (`tools/LICENSE`).
- Apps: the `license` of each `module.toml`. FT8 uses ft8_lib (MIT, `third_party/ft8_lib`).
- MAHJONG's tile pictures (`mods/mahjong/data/MJTILES.BIN`): our own pictures and Noto Sans JP (SIL Open
  Font License 1.1, `mods/mahjong/fonts/`).
- Sources and trademarks: [NOTICE.md](NOTICE.md).

## 11. For developers

Run the tool tests as below. The tests that need the IC-705's program are skipped without
`work\705J140\program.bin`; make it from the plain DAT:

```powershell
.venv\Scripts\python -m tools.ic705mod flash work\firmware\705J140.plain.dat work\705J140
.venv\Scripts\python -m unittest tests.test_ic705mod
```

## 12. Checked and not checked

Checked (2026-12-20):
- What is built here is the same, byte for byte, as what this project's original (private) workspace
  builds (the set of ten IC-705 apps, the IC-7300 set of FT8, MAHJONG, METEOR and MSK144, the finished
  IC-705 DAT).
- IC-705: in the public emulator, start-up and every app's tests of the ten-app set (133 checks)
  passed, with card data (countries, flags, meteor showers, tiles) made by this repository's tools.
- IC-7300: the set of FT8, MAHJONG, METEOR and MSK144 passed the original workspace's emulator tests
  (4 checks; not yet run in the public emulator).
- The data tools' outputs (countries, flags, aircraft, tiles) are the same, byte for byte, as the
  original workspace's.

- From an empty folder, sections 2-4 and 7 and docs/data.md were run as written
  ([docs/checks/clean-run.md](docs/checks/clean-run.md)). The IC-705 checks (verify): 91 of 91. The
  IC-7300: the modified DAT starts and its resident part runs.

Checked on a radio (the author's radios, up to 2026-12-22):
- Going back to the original side with a long press of POWER (IC-705 and IC-7300).
- The IC-7300 starts with the modified DAT, its resident part runs, and MAHJONG can be chosen from the
  card and run.

Not checked:
- `pip install` (the run from an empty folder used an environment with the same package versions).
- Other operating systems than Windows.
