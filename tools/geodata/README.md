# tools/geodata：位置表示の表を作る道具

位置表示のモジュール（GEOLOC）が SD カードから引く表を、公開データから PC で作ります。表の形式は `geofile.py` と `lookup.py` にあります。このファイルには、作り方と作り直し方を書きます。

IC-705 のファームとは関係のない道具です。地理データだけを扱います。

## ファイル

| ファイル | 役割 | 使うライブラリ |
| --- | --- | --- |
| `build_areas.py` | 市区町村と町丁・字の表（日本郵便のローマ字入り。`work\geodata\src\jpost\KEN_ALL_ROME.CSV` を使う）（`muni.bin`、`muniqt.bin`、`town.bin`、`townqt.bin`）を作る | NumPy |
| `build_sotapota.py` | SOTAPOTA データセット（v0.12）を、点の表と区域の表に変換する | NumPy |
| `build_points.py` | 点の表（`.bin`、`.txt`）の書き出し。CSV 1 枚からも作れる | 標準ライブラリだけ |
| `lookup.py` | 表を引く参照用の実装（無線機の側のモデル。seek と read だけで引く。区域の判定を含む） | 標準ライブラリだけ |
| `render_screen.py` | 表から画面サンプル（SVG、英数字、赤と白）を作る。実機の画面ではない | 標準ライブラリだけ |
| `verify.py` | 表を元の境界の形と照らし合わせ、確かめ用の組を書き出す | NumPy |
| `crosscheck_mesh.py` | 統計局の「市区町村別メッシュ・コード一覧」と比べる | 標準ライブラリだけ |
| `meshcode.py` | 地域メッシュのコード、表の格子、グリッドロケーターの計算 | 標準ライブラリだけ |
| `shp.py`、`dbf.py` | シェープファイルの読み込み | `shp.py` だけ NumPy |
| `geofile.py` | 表のファイルの共通ヘッダー | 標準ライブラリだけ |
| `testpoints.csv` | 手で選んだ確かめ用の地点と、手で書いた期待値 | |

NumPy は、境界を格子に塗り分けるところだけに使います（純粋な Python では数時間かかるため）。無線機の側と同じ引き方をする `lookup.py` は、標準ライブラリだけで書いてあります。

## 準備

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install numpy
```

## 元データの置き場所

`work\geodata\src\`（このリポジトリの中。Git には入りません）に、次のとおり置きます。元データは、それぞれの出どころの利用条件に従って、各自が取ってください。

| フォルダー | 中身 | 取り方 |
| --- | --- | --- |
| `n03/` | `N03-20260101.shp`、`.dbf`、`.shx`、`.prj`、`.cpg` | 国土数値情報「行政区域」2026 年版の全国の zip（https://nlftp.mlit.go.jp/ksj/gml/data/N03/N03-2026/N03-20260101_GML.zip 、約 770MB）から、この 5 つだけを取り出す |
| `estat_town/` | `A002005212020DDSWC01-JGD2011.zip` ～ `47` | e-Stat の境界データ、2020 年国勢調査の小地域（町丁・字等）、世界測地系の緯度経度、シェープ形式。都道府県ごとに `https://www.e-stat.go.jp/gis/statmap-search/data?dlserveyId=A002005212020&code=NN&coordSys=1&format=shape&downloadType=5&datum=2011`（NN = 01～47）。zip は `build_areas.py` が `estat_town/shp/` に展開する |
| `jpost/` | `KEN_ALL_ROME.CSV`（zip を展開したもの） | 日本郵便「郵便番号データ（ローマ字）」https://www.post.japanpost.jp/service/search/zipcode/download/roman-zip.html の `KEN_ALL_ROME.zip` |
| `mesh/` | `01.csv` ～ `47.csv` | 統計局「市区町村別メッシュ・コード一覧」https://www.stat.go.jp/data/mesh/csv/NN.csv （照合だけに使う） |
| `jcc/` | `munitable.csv`、`LICENSE` | https://github.com/jl1nie/JCC-JCG-List のコミット `fc0fec8c7a05023b40090d46136f67fbf603ff03` の `munitable.csv` と `LICENSE` |
| `sotapota/` | SOTAPOTA データセット v0.12 の展開 | ユーザーが別に用意した zip（下の「SOTA / POTA」） |

## 作り方

```powershell
.venv\Scripts\python -I tools\geodata\build_areas.py --date 20261128
.venv\Scripts\python -I tools\geodata\verify.py
python -I tools\geodata\crosscheck_mesh.py
```

- `build_areas.py` は、全国で 20～30 分ほどかかります。試すときは `--only 5339`（1 次メッシュのコード）で 1 区画だけ作れます。
- `--date` は、表のヘッダーに書く日付です。同じ元データと同じ日付なら、同じ表ができます。
- 出力は `work\geodata\tables\`、確かめの結果は `work\geodata\tests\` です。できた表を、カードの `IC-705\GEO\` に置きます。

## SOTA / POTA

**注意：SOTA のデータを、公開するアプリで使うことについては、SOTA（Summits on the Air）に問い合わせてください。** このプロジェクトは、SOTA のデータを入れておらず、その利用の可否を判断しません。POTA のデータも、POTA（Parks on the Air）の条件を各自で確かめてください。

山頂と公園の一覧の表は、SOTAPOTA データセット（v0.12）から作ります。このデータセットは、このリポジトリに入っていません。公開もしていません。データセットを持っている人だけが、SOTA と POTA の表を作れます。無くても、市区町村などのほかの表は作れて、GEOLOC は動きます（山頂と公園の表示が出ないだけです）。

```powershell
# データセットの zip を work\geodata\src\sotapota\ に展開しておく
.venv\Scripts\python -I tools\geodata\build_sotapota.py --date YYYYMMDD
.venv\Scripts\python -I tools\geodata\verify.py
```

- `build_sotapota.py` は、`release/sota_lookup.csv`、`pota_lookup.csv` を正本として、点の表（`sota.bin`、`pota.bin`、`sota.txt`、`pota.txt`）と、区域の表（`sotazone.bin`、`potazone.bin`）を作る。区域は `preferred_file`、`preferred_feature_index` の 1 つだけ。参照番号が合わなければ止まる。NumPy を使う（間引きのため）。10～20 秒。
- `--tol-sota`（3 m）、`--tol-pota`（15 m）、`--min-ring-m2`（2 000）で、区域の間引きを変えられる。
- CSV 1 枚から作る `build_points.py`（参照番号、名前、緯度、経度の列）もある。データセットを使わないときの簡易版。

## 市区町村が変わったとき

- 国土数値情報「行政区域」の新しい版（毎年 1 月 1 日時点）に置き換え、`build_areas.py` の `load_n03` のファイル名を直す。
- `munitable.csv` に新しい市区町村コードがないと、`build_areas_report.txt` に `not in munitable` と出る。そのときは JCC/JCG の表の更新を待つか、手で補う。
- 町丁・字は 2020 年の国勢調査の境界です。2025 年の国勢調査の小地域の境界が e-Stat で公開されたら、`dlserveyId` を新しいものに替えて作り直す。
