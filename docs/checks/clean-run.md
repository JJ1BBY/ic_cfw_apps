# 空のフォルダーから、説明のとおりに流した記録（2026-12-20、段階 S6）

## 1. 環境

- Windows 11 x64、Python 3.14.3、arm-none-eabi-gcc 14.3.Rel1。
- 空のフォルダー `D:\src\cfw_s6\` に、このリポジトリ（コミット 6163923）と、公開のエミュレーター（GitHub の main、ff15294）を clone した。エミュレーターは、手を加えていない clone のまま（Unicorn は PyPI のもの。速くした版は入れていない）。
- **`pip install` は流していない**（パッケージを落とすため）。同じ版のパッケージが入った、前からの環境（`.venv`）を使った。
- 利用者が用意するファイル：IC-705 の外した形の DAT と、IC-7300 の更新ファイルを `work\firmware\` に置いた（この記録の作り手の、自分で用意した物）。

## 2. 流したことと結果

| README の章 | したこと | 結果 |
| --- | --- | --- |
| 2 | `check-plain` | 「reads as a plain DAT」 |
| 3 | IC-705 の組み立て（README の例の 6 つのアプリ） | `MODS\` に 6 つの .ICM と `AFSK.ICL`、`LIST.TXT`、`mod.plain.dat`、`flash_b.bin`、`part_a.img`。署名の鍵が自動でできた |
| 3 | IC-7300 の組み立て（MAHJONG） | `MODS\`（MAHJONG.ICM、AFSK.ICL）、`mod.dat`、`flash_a.bin` |
| 4 | `mod.plain.dat` を更新ファイルの形に戻し（利用者の方法の代わりに、この記録の作り手の手元の道具を使った）、`finish` | DAT ができた。非公開の作業場所の DAT の検査（長さ、3 つの MD5、全部の展開）に合格。外した形のままのファイルは `finish` が断った |
| 7（IC-705） | `flash` で純正の像、エミュレーターで EEPROM（09:31〜09:35、4 分 29 秒）、`fat32 put` で SD カードの像 | 像、EEPROM、カードの `IC-705\MODS\` に 8 つのファイル |
| 3 の確かめ | `tools.ft8host.build` のあと `verify`（カードのデータは 5 の物） | 下の 3 節 |
| 7（IC-7300） | エミュレーターの README のとおりに EEPROM（約 18 秒）、`mod.dat` で起動の確かめ（`bootcheck7300`）、`fat32 put` | メイン画面まで起動。モジュールの層（GR3）が作られていた（純正の DAT では作られない）＝常駐部が動いている。カードの `IC-7300\MODS\` に 3 つのファイル |
| docs/data.md | 国旗の絵（flag-icons の SVG から）、国の表、機体の表、国旗の表、流星群の表、牌の絵 | どれも、非公開の作業場所でカードに入れてきた物とバイトまで同じ（流星群の表は、作った日付が同じ今日なので同じ） |
| ― | 道具の試験（`tests.test_ic705mod`） | 92 件 OK、41 件は利用者のプログラムのファイルが無いので飛ばした |

## 3. verify の結果

- 1 回目（09:35〜09:46）：PASS 90、FAIL 1。落ちたのは FT8 の「受信した CQ を復号してログに出す」で、PC の FT8 の道具（`work\bin\gen_ft8`）が無かったため。README にその組み立ての行が無かった（4 節で直した）。
- 2 回目（`python -m tools.ft8host.build` のあと、09:46〜09:57、11 分）：**PASS 91、FAIL 0**、「all checks passed」。起動して改造の面で動くこと、カードの 6 つのアプリと AFSK.ICL の検査、各アプリの試験、送信の範囲を変えるアプリが無いことなど。

## 4. 説明を直した所

- 3 章の `verify` の例の EEPROM の場所を、7 章で作る場所（`..\ic705-emulator\work\eeprom_after_init.bin`）に直した。
- 3 章の `verify` の前に、FT8 の試験の道具を組み立てる行（`python -m tools.ft8host.build`）を足した（無いと FT8 の試験 1 件が落ちた）。
- docs/data.md：rsvg-convert の場所が違うときの `--rsvg`。
- 道具の試験が飛ばす 41 件のために、`flash` が `program.bin` も書くようにし、README に「開発する人へ」を足した。

## 5. 流していないこと

- `pip install`（上の 1 節）。
- エミュレーターのウィンドウ（`emu_unicorn.gui`）。操作が要るので、IC-705 は `verify`（ウィンドウなしで起動し、カードからアプリを読み込んで試験する）で代えた。IC-7300 は、起動と常駐部が動くことまで。**IC-7300 でカードから MAHJONG を選んで動かすことは、公開のエミュレーターでは確かめていない。**
- GEOLOC の表（元のデータを落として 20〜30 分）、APRS の地図、流星群の一覧からの CSV 作り（IAU の一覧がこの PC に無い）。
- 実機。
