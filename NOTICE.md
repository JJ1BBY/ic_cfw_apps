# Notice / 表示

## Unofficial / 非公式

This project is not affiliated with, made, endorsed or supported by Icom Inc. "Icom", "アイコム", "IC-705",
"IC-7300" and "IC-9700" are trademarks or registered trademarks of Icom Inc. They are used only to identify the
radios this project's modules run on. "Arm" is a trademark of Arm Limited; "Renesas" and "RZ/A1H" of
Renesas Electronics Corporation.

このプロジェクトは、アイコム株式会社とは関係がなく、同社が作ったもの、認めたもの、支援するものではありません。「Icom」「アイコム」「IC-705」「IC-7300」「IC-9700」はアイコム株式会社の商標または登録商標で、このプロジェクトのモジュールが動く無線機を示すためだけに使っています。「Arm」は Arm Limited の、「Renesas」「RZ/A1H」はルネサス エレクトロニクス株式会社の商標です。

## No firmware, no Icom material / ファームウェアと Icom の資料は入っていない

This repository contains no Icom firmware, no part of it, and nothing decoded or derived from it, no
code, key or table for removing or applying the obfuscation of Icom's update files, and no code,
instructions, text, pictures, fonts or tables of Icom's. What a build needs from the firmware is taken,
at build time, from each user's own firmware. The firmware addresses in `core/profiles/` were found by
our own analysis of the firmware (running it in an emulator and reading its program code); they are
numbers, not copies of the firmware. Names of keys and menu items follow the radios' instruction
manuals. The checks made: [docs/checks/copyright.md](docs/checks/copyright.md).

このリポジトリには、Icom のファームウェア、その一部、それを復号・展開したものやそこから作ったものも、Icom の更新ファイルの難読化を外す・かけるコード・鍵・表も、Icom のコード・命令・文字・絵・フォント・表も入っていません。組み立てにファームウェアから要るものは、組み立てるときに、使う人の純正ファームウェアから取ります。`core/profiles/` のファームウェアの番地は、私たち自身の解析（エミュレーターの中でファームウェアを動かして見ること、プログラムのコードを読むこと）で見つけたもので、数であって、ファームウェアの写しではありません。キーやメニューの名前は、取扱説明書の呼び方に合わせています。確かめの記録：[docs/checks/copyright.md](docs/checks/copyright.md)。

## Third-party components / 外の部品

| Component | Where | License |
| --- | --- | --- |
| ft8_lib (Kārlis Goba), https://github.com/kgoba/ft8_lib | `third_party/ft8_lib` | MIT |
| KISS FFT (inside ft8_lib) | `third_party/ft8_lib/fft` | BSD-3-Clause |
| Noto Sans JP (as pictures only, in `MJTILES.BIN`) | `mods/mahjong/data`, `mods/mahjong/fonts/OFL-NotoSansJP.txt` | SIL Open Font License 1.1 |
| The public emulator ic705-emulator (used from its own clone, not copied) | https://github.com/JJ1BBY/ic705-emulator | GPL-2.0-only |

## Data sources / データの出どころ

Only one table of data is in this repository: `data/meteor/meo13_table3.csv` (numbers of NASA MEO
Report 13, table 3; sources in `data/meteor/README.md`). Everything else each user makes from the
sources below, under their terms ([docs/data.md](docs/data.md)).

このリポジトリに入っているデータの表は、`data/meteor/meo13_table3.csv`（NASA MEO Report 13 の表 3 の数。出典は `data/meteor/README.md`）だけです。ほかは、各自が下の出どころから、その条件に従って作ります（[docs/data.md](docs/data.md)）。

- Amateur Radio Country Files (AD1C), cty.dat — https://www.country-files.com/
- flag-icons (MIT) — https://github.com/lipis/flag-icons
- The OpenSky Network aircraft database (unlicensed; check its terms yourself) — https://opensky-network.org/data/aircraft ; M. Schäfer et al., "Bringing up OpenSky: A large-scale ADS-B sensor network for research", IPSN 2014
- 国土数値情報「行政区域」（CC BY 4.0）、e-Stat 境界データ、日本郵便 郵便番号データ、JCC-JCG-List（Apache-2.0）
- SOTA and POTA data: ask Summits on the Air about using SOTA's data in an app made public; check POTA's terms yourself. / SOTA のデータを公開するアプリで使うことは、SOTA に問い合わせてください。POTA の条件は各自で確かめてください。
- IAU Meteor Data Center, established meteor showers — https://ta3.sk/IAUC22DB/MDC2022 ; Jenniskens et al. 2020, PSS 182, 104821
- NASA Meteoroid Environment Office, Report 13 — https://ntrs.nasa.gov/citations/20240005599
- OpenStreetMap (ODbL 1.0), © OpenStreetMap contributors
