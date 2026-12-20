# APRS RX の地図（MAP.BIN）の作り方

APRS RX（IC-705 の改造モジュール）の地図は、SD カードの `IC-705\APRS\MAP.BIN` に置く 1 つのファイルです。
OpenStreetMap（OSM）のデータから、この PC で作ります。地図に入れるのは、主な道路、鉄道、川と湖、地名と駅の名前です。

- 地図のデータは OpenStreetMap のもので、ライセンスは ODbL 1.0 です。自分で作った MAP.BIN を人に配るときは、ODbL の条件に従ってください（データを配るときの条件があります。https://www.openstreetmap.org/copyright ）。本体の地図の右下には、出典「(c) OpenStreetMap contributors」が出ます。
- 作るのに要るもの：Windows の PC、Python 3.10 以上と Pillow（このリポジトリの道具と同じ）。大きな地域の `.osm.pbf` を使うときは、pyosmium も入れます（下の 2）。

## 1. 範囲を決める

地図にしたい範囲を、緯度と経度の四角（南, 西, 北, 東）か、市や県の名前で決めます。

- 例：茅野市のまわり `35.900,138.050,36.060,138.400`（南 35.9°、西 138.05°、北 36.06°、東 138.4°）
- 例：長野県全体 `35.19,137.32,37.03,138.74`
- 四角の値は、地図のサイト（openstreetmap.org で右クリック「ここを中心に表示」など）で調べられます。

目安：市くらいなら MAP.BIN は 100〜200 KB、県全体で 2〜3 MB です（長野県で 2.2 MB）。

## 2. データを取る（どちらか）

### A. 狭い範囲（市、県の主な道路まで）：Overpass に 1 回だけ問い合わせる

追加のソフトは要りません。

```powershell
python -m tools.aprsmap.fetch --area 茅野市 -o work\map\raw\chino.osm
```

```powershell
python -m tools.aprsmap.fetch --bbox 35.900,138.050,36.060,138.400 -o work\map\raw\chino.osm
```

- `--area` には、OSM の行政区域の名前（「長野県」「茅野市」など）を書きます。
- Overpass の公開の窓口は、手で 1 回ずつ問い合わせるためのものです（1 日 1 万回・1 GB くらいまで）。同じ問い合わせをくり返したり、ほかのプログラムから続けて呼んだりしないでください。
- 返ってくるまで数十秒〜数分かかります。長野県全体で 71 MB でした。
- `--print` を付けると、問い合わせの文だけを表示します。overpass-turbo.eu に貼って、ブラウザーで取ることもできます（「エクスポート」→「生の OSM データ」）。

### B. 広い範囲（地方まるごと）：地方のファイル（.osm.pbf）を取る

1. pyosmium を入れる（1 回だけ）：

```powershell
python -m pip install osmium
```

2. Geofabrik（ https://download.geofabrik.de/asia/japan.html ）から、自分の地方の `.osm.pbf` をブラウザーで取ります。
   - 関東 506 MB、中部 501 MB、近畿 341 MB、九州 305 MB、東北 300 MB、中国 229 MB、北海道 182 MB、四国 88.6 MB（2026-12-15 の頁の値）。
   - 県ごとのファイルはありません。地方のファイルから、1 で決めた範囲だけを取り出します。
3. 次の 3 の `build` に、そのファイルをそのまま渡します（`.pbf` で終わる名前なら pyosmium で読みます）。地方のファイルを読むのに数分かかり、メモリーを数 GB 使います。

## 3. MAP.BIN を作る

```powershell
python -m tools.aprsmap.build work\map\raw\chino.osm --bbox 35.900,138.050,36.060,138.400 -o work\map\MAP.BIN
```

```powershell
python -m tools.aprsmap.build chubu-latest.osm.pbf --bbox 35.19,137.32,37.03,138.74 -o work\map\MAP.BIN
```

- 取ったファイルをいくつか並べると、1 つの MAP.BIN にまとめます（例：自宅のまわりと、よく行く場所）。`--bbox` には、全部を含む四角を書きます。
- タイル 1 枚が 8 KB を超えるところは、細い道から先に省かれます（そのとき「left out」と表示します）。

PC で見本の絵を作って確かめられます（線は本体と同じ描き方、字は PC のフォント）：

```powershell
python -m tools.aprsmap.preview work\map\MAP.BIN --at 35.9958,138.1584 --zoom 3 --names ja -o work\map\look.png
```

## 4. カードに入れる

1. SD カードを PC に差し、`IC-705\APRS\` フォルダーに `MAP.BIN` を置きます（前のものがあれば置き換え）。
2. 本体で APRS RX を開き、[MAP] を触ります。GPS が測位していれば自局を真ん中に、していなければ地図の真ん中を出します。
3. 地名を英語の表記にしたいときは、`IC-705\APRS.SET` に `map_kanji=false` の 1 行を書きます。
