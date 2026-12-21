# ic_cfw_apps

Icom の無線機 IC-705 と IC-7300 で動く、自作のアプリ（モジュール）と、それを動かすための改造ファームウェアの更新ファイル（DAT）を、**各自が自分の純正ファームウェアから組み立てる**ための道具です。

English: [README.md](README.md)

このプロジェクトは、アイコム株式会社とは関係がありません。Icom のファームウェアは入っていません（[NOTICE.md](NOTICE.md)）。

## 注意：法令と手続き

- 改造したファームウェアを実機に書き込んで、送信の機能を含むアプリを使う場合は、無線局の変更申請が必要です。
- 独自の機能を加えて書き込む場合なども含め、関係する法令に基づく判断と対応は、各自が行ってください。
- その判断と手続きは、このプロジェクトの範囲ではありません。このプロジェクトは、それについて助言せず、責任も負いません。
- 改造したファームウェアは、各自が、自分で入手した純正のファームウェアを使い、自分の責任で、自分の無線機か、エミュレーターで動かしてください。エミュレーターなら、実機に書き込まずに試せます（7 章）。
- 送信について、くわしくは 8 章を読んでください。

## 1. 何ができるか

改造したファームウェアには、2 つの「面」があります。

- 純正の面：Icom のファームウェアそのもの。
- 改造の面：純正のプログラムに、小さな常駐部（アプリを読み込むローダー）を足したもの。

改造の面で動いているとき、アプリを SD カードから選んで動かせます。アプリは、本体の画面の一部や全部に描き、本体の受信の音などを使います。純正の面へは、いつでも POWER の長押しで戻れます（6 章）。

| アプリ | フォルダー | IC-705 | IC-7300 | 送信 |
| --- | --- | --- | --- | --- |
| [FT8 / FT4](https://github.com/JJ1BBY/ic_cfw_apps/wiki/FT8) | `mods/ft8` | ○ | ○（※） | する（FT8/FT4 の音） |
| [ACARS RX List](https://github.com/JJ1BBY/ic_cfw_apps/wiki/ACARS) | `mods/acars` | ○ | ― | しない |
| [位置表示（GEOLOC）](https://github.com/JJ1BBY/ic_cfw_apps/wiki/GEOLOC) | `mods/geoloc` | ○ | ― | しない |
| [APRS RX](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS) | `mods/aprs` | ○ | ― | する（ビーコン） |
| [APRS IGATE](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS) | `mods/aprsigate` | ○ | ― | しない |
| [APRS MSG](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS) | `mods/aprsmsg` | ○ | ― | する（メッセージ、ビーコン） |
| [APRS PLUS](https://github.com/JJ1BBY/ic_cfw_apps/wiki/APRS) | `mods/aprsplus` | ○ | ― | する（ビーコン、メッセージ） |
| [METEOR（流星群）](https://github.com/JJ1BBY/ic_cfw_apps/wiki/METEOR) | `mods/meteor` | ○ | ○（※） | しない |
| [MSK144 RX](https://github.com/JJ1BBY/ic_cfw_apps/wiki/MSK144) | `mods/msk144` | ○ | ○ | しない |
| [MAHJONG（4 人麻雀）](https://github.com/JJ1BBY/ic_cfw_apps/wiki/MAHJONG) | `mods/mahjong` | ○ | ○（※） | する（卓のやり取り、DV か FM） |
| SDK の見本 | `mods/examples/*` | ○ | ― | 見本による |

アプリの名前から、そのアプリの Wiki のページに飛べます。各アプリの画面と操作方法は、[Wiki](https://github.com/JJ1BBY/ic_cfw_apps/wiki) にあります（日本語と英語。画面は IC-705 のエミュレーターで撮ったもの）。

- APRS の 4 つと、FM の卓の MAHJONG は、共通の部品 `AFSK.ICL`（`libs/afsk`）を使います。組み立てると、モジュールと一緒にできます。
- アプリのファイル（`.ICM`）は、どの機種にも同じ形です。MAHJONG、MSK144、METEOR は、IC-705 用に組み立てたファイルが、IC-7300 でもそのまま動きます。
- FT8 は、機種ごとに別のファイルです（IC-7300 は浮動小数点のレジスターが少ないため）。IC-7300 で使うときは、IC-7300 の純正の DAT で組み立ててください。
- ※ IC-7300 での違い：
  - FT8：IC-7300 でも、モードの一覧の右上（↩ の上）に［FT8］ボタンが出ます。押すと、プリセットの「2: FT8」を読み込んで（DATA を切って USB にして）始め、一覧を閉じます。もう一度押すと止めて、前のプリセットに戻します。ランチャーから起動しても同じです。IC-7300 のプリセット（MENU の 2 ページ目の PRESET）は、本体のファームウェアの更新で増えた機能で、取扱説明書には載っていません。周波数は自分で合わせます。
  - MAHJONG：IC-7300 には DV が無いので、卓は FM だけです（メニューは FM TABLE）。自局の符号は、本体の SET > ディスプレイ設定 > コールサインから取ります。空のときは `MAHJONG.SET` の `call=` を使います。
  - METEOR：IC-7300 には GPS が無いので、位置はアプリの設定（緯度・経度）を使います。
- AICW は、このリポジトリには入れていません。
- 動く版：IC-705 は日本語版 1.40、IC-7300 は 1.43 です。ほかの版では組み立てられません（道具が止まります）。

## 2. 用意するもの

### PC

- Windows 11（ほかの OS は試していません）。
- Python 3.14（3.14.3 で試しました）。
- Arm GNU Toolchain（`arm-none-eabi-gcc`、14.3.Rel1 で試しました）。PATH に入れてください。
- 公開のエミュレーター [ic705-emulator](https://github.com/JJ1BBY/ic705-emulator) の clone。IC-7300 の更新ファイルの扱い、LZSS、SD カードの像、エミュレーターそのものに使います。このリポジトリの横（`..\ic705-emulator`）に置くか、環境変数 `IC_EMULATOR` にそのフォルダーを書きます。

```powershell
git clone https://github.com/JJ1BBY/ic705-emulator ..\ic705-emulator
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt -r ..\ic705-emulator\requirements.txt
```

### 自分の純正ファームウェア

各自が Icom のホームページから、条件を読んで入手してください。このリポジトリには入っていません。

| 機種 | 用意するファイル | 置く場所（例） |
| --- | --- | --- |
| IC-705 | **外した形の DAT**：純正の更新ファイル（`705J140.dat`）の 3 つの部分（main、part_a、part_b）の難読化を外したもの。ファイルの並びと長さは更新ファイルと同じ | `work\firmware\705J140.plain.dat` |
| IC-7300 | 純正の更新ファイルそのもの（`7300_143.dat`）。難読化されていないので、そのまま使います | `work\firmware\7300_143.dat` |

**IC-705 の難読化を外す方法と道具は、このプロジェクトの範囲外です。** このリポジトリには入っていません。質問にも答えません。その方法、ファームウェア、そこから作った物を、Issue や Pull Request に書いたり添付したりしないでください。

用意した IC-705 のファイルが正しい形か、確かめられます（プログラムと部品が展開できるかを見ます）：

```powershell
.venv\Scripts\python -m tools.ic705mod check-plain work\firmware\705J140.plain.dat
```

## 3. 組み立てる

### IC-705

使うアプリを `--mod` で並べます。`--split --sd` で、常駐部と、SD カードに置くアプリのファイルを作ります。

```powershell
.venv\Scripts\python -m tools.ic705mod build --dat work\firmware\705J140.plain.dat --mod mods\ft8 --mod mods\geoloc --mod mods\acars --mod mods\mahjong --mod mods\meteor --mod mods\msk144 --split --sd --out work\out\705
```

できるもの（`work\out\705\`）：

| ファイル | 中身 |
| --- | --- |
| `MODS\` | アプリのファイル（`*.ICM`）、共通の部品（`AFSK.ICL`）、一覧（`LIST.TXT`） |
| `mod.plain.dat` | 外した形の、改造の DAT（4 章で仕上げる） |
| `flash_b.bin`、`part_a.img` | エミュレーター用の像（7 章） |
| `report.json` | 大きさ、使った許可など |

- アプリの設定は `--set <アプリの id>.<名前>=<値>` で変えられます（例：`--set org.ic705cleanroom.ft8.qso=true`）。設定の名前と意味は、各アプリの `module.toml` の `[[settings]]` にあります。
- 署名の鍵（`work\keys\module.key`）が、初めて組み立てるときに自動で作られます。改造の DAT とアプリのファイルは、この鍵で結び付いています。**鍵は人に渡さないでください。** 鍵を変えると、前に作ったアプリのファイルは読み込まれません。
- `--cfw A` を付けると、本体の版の表示に「CFW 1.40A」のように出ます。

### IC-7300

```powershell
.venv\Scripts\python -m tools.ic705mod build --dat work\firmware\7300_143.dat --mod mods\ft8 --mod mods\mahjong --mod mods\meteor --mod mods\msk144 --split --sd --out work\out\7300
```

できるもの（`work\out\7300\`）：`MODS\`、`mod.dat`（そのまま本体に入れられる改造の DAT）、`flash_a.bin`（エミュレーター用）、`report.json`。

### 組み立ての前の確かめ（任意）

IC-705 の組み立ては、書き込む前に、エミュレーターで起動と各アプリの試験までを確かめられます（初期化済みの EEPROM が要ります。7 章）。FT8 の試験に使う PC の道具を、初めに 1 回だけ組み立てます。

```powershell
.venv\Scripts\python -m tools.ft8host.build
.venv\Scripts\python -m tools.ic705mod verify --out work\out\705 --dat work\firmware\705J140.plain.dat --eeprom ..\ic705-emulator\work\eeprom_after_init.bin
```

アプリが SD カードのデータを使う試験は、`--card-file IC-705/FT8/CTY.BIN=work\out\CTY.BIN` のように、データを渡します。

## 4. 実機用の DAT を仕上げる

### IC-705

1. `mod.plain.dat` を、**自分の方法で**更新ファイルの形に戻します（2 章で外したのと逆の向き）。このプロジェクトは、その方法を持っていません。
2. 戻したファイルの MD5 の欄を、道具で書き直します（新しいファイル名で書き出します）：

```powershell
.venv\Scripts\python -m tools.ic705mod finish work\out\705\mod.turned.dat work\out\705\705MOD.DAT
```

`finish` は、まだ外した形のままのファイルを受け付けません。

### IC-7300

`mod.dat` がそのまま使えます。

## 5. 実機に入れる

**書き込む前に、冒頭の「注意：法令と手続き」を読んでください。** 書き込みは、各自の責任です。

1. 本体で形式を作った SD カードを用意します。
2. 改造の DAT を、カードの機種のフォルダーに写します。
   - IC-705：`IC-705\` フォルダー（例：`IC-705\705MOD.DAT`）。
   - IC-7300：`IC-7300\` フォルダー。
3. アプリを写します。組み立ての `MODS\` の中身を、カードの `IC-705\MODS\`（IC-7300 は `IC-7300\MODS\`）に置きます。改造の DAT を作り直したら、`MODS\` も同じ組み立てのものに入れ替えます。
4. アプリが使うデータがあれば、カードに置きます（[docs/data.md](docs/data.md)）。
5. **純正の面で起動していることを確かめてから**、取扱説明書の「ファームアップ」の手順で、改造の DAT を選んで更新します。本体は、いま動いていない側の面に書き込みます。
6. 更新が終わると、改造の面で起動します。本体の版の表示に「CFW」が付きます。

**大事：改造の DAT も純正の DAT も、いつも純正の面から書いてください。** 本体の更新は、いつも「いま動いていない側の面」に書きます。改造の面で動いているときに更新すると、純正の入っている面が上書きされ、純正の面が無くなります。改造の面からの更新を止める仕組みは、今は切ってあります。改造の面にいるときは、先に 6 章で純正の面に戻ってください。

## 6. 純正に戻す（POWER の長押し）

改造の面で動いているとき：

1. 電源を切ります。
2. POWER を押したまま電源を入れ、画面が出てから約 3 秒後に離します（電源を入れてから 30 秒より前に離してください。押したままの時間が長すぎると、キーと見なしません）。
3. 電源を入れ直すと、もう一方の面（純正の面）で起動します。

- この戻し方は、実機で確かめました（IC-705、IC-7300）。もし戻れなかったときは、SD カードを抜いて電源を入れると、アプリは読み込まれず、本体と常駐部だけが動きます。
- 改造の面に戻るには、5 章と同じく、純正の面からもう一度改造の DAT で更新します。ブートローダー（起動のときに面を選ぶプログラム）は純正のままで、純正の面には長押しの仕組みがありません。そのため、純正の面から改造の面へ切り替える方法はなく、改造の DAT でもう一度ファームアップする必要があります。

## 7. エミュレーターで動かす

公開のエミュレーター（[ic705-emulator](https://github.com/JJ1BBY/ic705-emulator)）で、実機に書き込まずにアプリを動かせます。コマンドは、エミュレーターのフォルダーで流します（`..\ic705-emulator`）。くわしくは、エミュレーターの README を見てください。

### IC-705

1. 純正のフラッシュの像を作ります（外した形の DAT から）：

```powershell
.venv\Scripts\python -m tools.ic705mod flash work\firmware\705J140.plain.dat ..\ic705-emulator\work\705J140
```

2. エミュレーターのフォルダーで、初期化済みの EEPROM を 1 回だけ作ります（約 4 分）：

```powershell
cd ..\ic705-emulator
.venv\Scripts\python -m emu_unicorn.run work\705J140\705J140.flash.bin --spi4 work\705J140\part_a.img --formatted-eeprom --steps 3600000000 --save-eeprom work\eeprom_after_init.bin
```

3. SD カードの像に、アプリと共通の部品（`AFSK.ICL` も）を置きます。データを使うアプリは、そのデータも置きます：

```powershell
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img put ..\ic_cfw_apps\work\out\705\MODS IC-705
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img ls
```

`MODS` フォルダーごと写すので、カードには `IC-705\MODS\*.ICM`、`IC-705\MODS\AFSK.ICL`、`IC-705\MODS\LIST.TXT` ができます。

4. 組み立ての `flash_b.bin`（改造の面に常駐部が入った像）で、ウィンドウを開きます。Settings の「SD card in the slot」で `work\emu_gui_sd.img` を選びます：

```powershell
.venv\Scripts\python -m emu_unicorn.gui ..\ic_cfw_apps\work\out\705\flash_b.bin --spi4 ..\ic_cfw_apps\work\out\705\part_a.img --eeprom work\eeprom_after_init.bin
```

5. 起動したら、QUICK を長く押すとアプリの一覧が出ます。

### IC-7300

1. エミュレーターの README の「IC-7300」の章のとおりに、純正の更新ファイルで EEPROM を作ります。
2. SD カードの像の `IC-7300` フォルダーに、アプリを置きます：

```powershell
.venv\Scripts\python -m tools.rza1h.fat32 work\emu_gui_sd.img put ..\ic_cfw_apps\work\out\7300\MODS IC-7300
```

3. 組み立ての `mod.dat` で、ウィンドウを開きます：

```powershell
.venv\Scripts\python -m emu_unicorn.gui ..\ic_cfw_apps\work\out\7300\mod.dat --eeprom work\ic7300\eeprom_after_init.bin
```

## 8. 送信について

- 改造したファームウェアで送信するには、**各局が、自分で変更申請をする必要があります**（冒頭の注意）。
- 送信するアプリ（1 章の表）は、次の決まりで作っています。
  - 新しく作るのは、変調部に渡す信号（音声などのベースバンド）、純正の送信経路への送信の開始と停止の頼み、CW のキーの上げ下げ（純正のキーヤーへ）だけです。
  - DSP のファームウェア、高周波の回路の動作と設定（送信できる周波数の範囲、出力の上限、変調の方式と深さ、占有する帯域）、純正の送信してよいかの判断は、変えません。
  - 周波数と電波型式は、純正の操作と同じ入口から、純正の範囲の中でだけ変えます。
  - 自動で送信する機能は、送信前の確かめ（チャンネルの使用中、ほかの送信の頼み、送信禁止）を通し、終わったら止め、時間切れでも止めます。
- 送信の周波数の範囲を変えるアプリは、組み立ての道具が受け付けません。

## 9. アプリが使うデータ

位置の表、機体の表、流星群の表、地図などは、このリポジトリに入っていません。入れていない理由と、作り方は [docs/data.md](docs/data.md) にあります。

## 10. ライセンス

- SDK（`sdk/`）と常駐部（`core/`）：MIT（それぞれの `LICENSE`）。
- 組み立ての道具（`tools/ic705mod`、`tools/ic705plain`、`tools/emulator.py`）：GPL-2.0-only（`tools/ic705mod/LICENSE`）。公開のエミュレーター（GPL-2.0-only）の道具を、別のリポジトリから読み込んで使うためです。
- データを作る道具（`tools/ft8cty`、`acars`、`geodata`、`meteor`、`aprsmap`、`mahjong`、`ft8host`）：MIT（`tools/LICENSE`）。
- アプリ：それぞれの `module.toml` の `license`。FT8 は ft8_lib（MIT、`third_party/ft8_lib`）を使います。
- MAHJONG の牌の絵（`mods/mahjong/data/MJTILES.BIN`）：自作の絵と Noto Sans JP（SIL Open Font License 1.1、`mods/mahjong/fonts/`）。
- 出典と商標：[NOTICE.md](NOTICE.md)。

## 11. 開発する人へ

道具の試験は、次で流せます。IC-705 のプログラムが要る試験は、`work\705J140\program.bin` が無いと飛ばします。外した形の DAT から作れます：

```powershell
.venv\Scripts\python -m tools.ic705mod flash work\firmware\705J140.plain.dat work\705J140
.venv\Scripts\python -m unittest tests.test_ic705mod
```

## 12. 確かめたこと・確かめていないこと

確かめたこと（2026-12-20）：
- 組み立てた物が、このプロジェクトの元の作業場所（非公開）で作った物と、バイトまで同じこと（IC-705 の 10 のアプリの組、IC-7300 の FT8・MAHJONG・METEOR・MSK144 の組、仕上げた IC-705 の DAT）。
- IC-705：公開のエミュレーターで、10 のアプリの組の起動と各アプリの試験（133 項目）がすべて合格。カードのデータ（国の表、国旗の表、流星群の表、牌の絵）は、このリポジトリの道具で作った物。
- IC-7300：FT8・MAHJONG・METEOR・MSK144 の組を、元の作業場所のエミュレーターの試験で動かし、4 項目合格（公開のエミュレーターでは、まだ流していません）。
- データを作る道具の出力（国の表、国旗の表、機体の表、牌の絵）が、元の作業場所の物とバイトまで同じこと。

- 空のフォルダーで、2〜4 章と 7 章、docs/data.md の手順を書いたとおりに流しました（[docs/checks/clean-run.md](docs/checks/clean-run.md)）。IC-705 の検査（verify）は 91 項目すべて合格。IC-7300 は、改造の DAT で起動し、常駐部が動くことまで。

実機で確かめたこと（作者の無線機、2026-12-22 まで）：
- POWER の長押しで純正の面に戻ること（IC-705、IC-7300）。
- IC-7300 で、改造の DAT で起動して常駐部が動き、カードから MAHJONG を選んで動かせること。

確かめていないこと：
- `pip install`（空のフォルダーの確かめでは、同じ版のパッケージが入った環境を使いました）。
- Windows 以外の OS。
