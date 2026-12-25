# アプリが使うデータ：入れていない理由と作り方

いくつかのアプリは、SD カードに置いたデータを読みます。このリポジトリには、そのデータを入れていません。各自が、それぞれの出どころの利用条件に従って元のデータを取り、下の道具で作ってください。無くても動くアプリは、その機能が使えないだけです。

作ったファイルは、IC-705 ではカードの `IC-705` フォルダーの下に、IC-7300 ではカードの `IC-7300` フォルダーの下に、IC-9700 ではカードの `IC-9700` フォルダーの下に置きます（この文書の `IC-705\…` は、IC-7300 では `IC-7300\…`、IC-9700 では `IC-9700\…` と読み替えてください。アプリの中の名前は同じで、IC-7300 と IC-9700 の常駐部が読み替えます）。

| カードのファイル | アプリ | 無いとき | 入れていない理由 | 作り方 |
| --- | --- | --- | --- | --- |
| （カードには置かない）署名の鍵 `work\keys\module.key` | 全部 | 初めて組み立てるときに、自動で作られる | 一人ひとり別の鍵。この鍵で、自分の無線機は自分の PC で作ったモジュールだけを読み込む | 自動。**人に渡さないでください** |
| `FT8\CTY.BIN` | FT8 | 国の欄が出ないだけ | 元のデータは更新が多く、各自が新しいものを取るほうがよい | 1. の手順 |
| `ACARS\ACDB.BIN` | ACARS | 詳しい画面に機体の情報が出ないだけ | 元のデータ（OpenSky Network の機体データベース）にライセンスがない | 2. の手順 |
| `ACARS\REG.BIN` | ACARS | 国旗が出ないだけ | 国籍記号の表は、各自が作る | 3. の手順 |
| `GEO\*.BIN` | GEOLOC | 位置の表が引けない | 元のデータの量が多く、各自が条件に従って取る。SOTA と POTA のデータは入れられない | 4. の手順 |
| `METEOR\SHOWERS.BIN` | METEOR | 動かない | IAU MDC の一覧は、各自が落とす | 5. の手順 |
| `APRS\MAP.BIN` | APRS の 4 つ | 地図が出ないだけ | OpenStreetMap のデータ（ODbL）。範囲は各自で選ぶ | 6. の手順 |
| `MJTILES.BIN`、`MJREADME.TXT` | MAHJONG | 動かない | **入れてある**（`mods/mahjong/data/`）。自作の絵と Noto Sans JP（SIL OFL 1.1） | そのまま写す。作り直すときは 7. |
| `FT8FREQ.TXT`、`METEOR\FREQS.TXT` | FT8、METEOR | 組み込みの周波数の表を使う | 各自の設定 | 各アプリの説明の書式で、自分で書く |

レピーターの一覧を使うアプリは、このリポジトリにはありません。

## 1. FT8 の国の表（CTY.BIN）

- 元のデータ：Amateur Radio Country Files（AD1C）の `cty.dat`（https://www.country-files.com/ ）。国旗の絵は flag-icons（MIT、https://github.com/lipis/flag-icons ）の `flags/4x3`。
- 国旗の絵を作るには、rsvg-convert（librsvg）が要ります。`C:\msys64\mingw64\bin\rsvg-convert.exe` 以外にあるときは、`--rsvg <パス>` で指定します。

```powershell
.venv\Scripts\python -m tools.ft8cty.flags work\flags\flag-icons\flags\4x3 work\flags\FLAGS.BIN
.venv\Scripts\python -m tools.ft8cty.make work\cty\cty.dat work\out\CTY.BIN work\flags\FLAGS.BIN
```

## 2. ACARS の機体の表（ACDB.BIN）

- **元のデータには、ライセンスがありません（「unlicensed」）。使ってよいか、どう使ってよいかは、OpenSky Network の条件を各自で確かめてください。** 作った ACDB.BIN を人に渡さないでください。
- 元のデータ：OpenSky Network の機体データベース（https://opensky-network.org/data/aircraft の `aircraft-database-complete-YYYY-MM.csv`）。
- 使う人が引用するときは、次を挙げてください：M. Schäfer et al., "Bringing up OpenSky: A large-scale ADS-B sensor network for research", IPSN 2014。
- 道具は、CSV の owner の列（個人の名前を含む）を読みません。

```powershell
.venv\Scripts\python -m tools.acars.acdb work\acars\aircraft-database-complete-YYYY-MM.csv work\out\ACDB.BIN
```

## 3. ACARS の国旗の表（REG.BIN）

- 国籍記号の表（`MARKS.csv`）を、各自が書きます。1 行に `記号,旗,桁`（記号はハイフンを除いた A-Z 0-9 の 1〜5 字、旗は flag-icons の名前（`jp` など）か `-`、桁は 0 か、その記号の後に続く数字の数）。国と記号の対応は、公開されている一覧を見て、事実だけを書いてください。
- 国旗の絵は、1. で作った `FLAGS.BIN` を使います。

```powershell
.venv\Scripts\python -m tools.acars.regbin work\acars\MARKS.csv work\flags\FLAGS.BIN work\out\REG.BIN
```

## 4. GEOLOC の位置の表（GEO\*.BIN）

- 手順は `tools/geodata/README.md` にあります。元のデータは、国土数値情報「行政区域」（CC BY 4.0）、e-Stat の境界データ、日本郵便の郵便番号データ、JCC-JCG-List（Apache-2.0）です。それぞれの出典の表示と条件に従ってください。
- **注意：SOTA のデータを、公開するアプリで使うことについては、SOTA（Summits on the Air）に問い合わせてください。** このプロジェクトは SOTA のデータを入れておらず、その利用の可否を判断しません。POTA のデータも、POTA（Parks on the Air）の条件を各自で確かめてください。
- 山頂と公園の表は、SOTAPOTA データセットを持っている人だけが作れます。無くても、ほかの表で GEOLOC は動きます。

## 5. METEOR の流星群の表（SHOWERS.BIN）

- 手順と出典は `data/meteor/README.md` にあります。
- IAU Meteor Data Center の確立した群の一覧は、各自が落とします。NASA MEO Report 13 の表 3 の数（`data/meteor/meo13_table3.csv`）は、このリポジトリに入れてあります（出典は同じ README）。

## 6. APRS の地図（MAP.BIN）

- 手順は `tools/aprsmap/README.md` にあります。
- 地図のデータは OpenStreetMap のもので、ライセンスは ODbL 1.0 です。作った MAP.BIN を人に渡すときは、ODbL の条件（出典の表示「© OpenStreetMap contributors」、作ったデータの共有の条件）に従ってください。
- 道具は、公開の Overpass API に、選んだ範囲の問い合わせだけを送ります。手で 1 回ずつ流してください。

## 7. MAHJONG の牌の絵（MJTILES.BIN）

- 入れてある `mods/mahjong/data/MJTILES.BIN` をそのまま使えます。
- 作り直すときは、PC に Noto Sans JP を入れてから流します。フォントそのものはファイルに入りません（絵だけ）。

```powershell
.venv\Scripts\python -m tools.mahjong.tiles work\out\MJTILES.BIN
```
