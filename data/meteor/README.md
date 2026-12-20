# 流星群のデータ（METEOR モジュール）

このフォルダーに入っているのは `meo13_table3.csv` だけです。IAU MDC の一覧は入っていません。各自が落としてください。

| ファイル | 中身 | 作り方 |
|---|---|---|
| `meo13_table3.csv` | NASA MEO Report 13 の表 3（38 群のレーダーの山の形とピークのフラックス）の数だけ | 報告の PDF の表から写した数（文章と図は写していない） |
| `showers.csv`（入っていない。各自が作る） | 1 行 1 群。IAU MDC の確立した群の全部。極大の太陽黄経、活動の期間、放射点とその動き、速さ、強さ（分かる群だけ。空は不明）、山の形、行ごとの出典 | `python -m tools.meteor.build_csv streamestablisheddata2026.txt data/meteor/meo13_table3.csv work/meteor/showers.csv` |

IAU MDC の一覧（`streamestablisheddata2026.txt`）は、https://ta3.sk/IAUC22DB/MDC2022 の Downloads の「Established Showers」から落とします。

カードの `C:\IC-705\METEOR\SHOWERS.BIN` は `python -m tools.meteor.showersbin work/meteor/showers.csv work/meteor/SHOWERS.BIN` で作ります（Git には入れない）。

## 出典

- IAU Meteor Data Center, list of established meteor showers (https://ta3.sk/IAUC22DB/MDC2022, `streamestablisheddata2026.txt`, last update 2026-11-23). Jenniskens, P.; Jopek, T.J.; Janches, D.; Hajduková, M.; Kokhirova, G.I.; Rudawska, R. 2020, Planetary and Space Science 182, 104821. 群ごとの値の論文は `showers.csv` の source の列（`MDC LP<番号> <論文>`）。
- NASA Meteoroid Environment Office, OSMA/MEO/Report-13: A. V. Moorhead, M. D. Campbell-Brown, P. G. Brown, "The Activity Profiles and Peak Flux of Radar Meteor Showers", 2024 (https://ntrs.nasa.gov/citations/20240005599). 数だけを使う（文章と図は写していない）。
- ZHR に相当する数の係数（582）は、NASA MEO の 2025 年の予報（https://ntrs.nasa.gov/citations/20240012381 、Work of the US Gov. Public Use Permitted）の表 3 の ZHR と、Report 13 のフラックスの比の中央値（`tools/meteor/build_csv.py`）。

**今年の極大の日時、その場所での放射点の高さ、見込みの数は、このモジュールの計算です。** IAU MDC や NASA の値ではありません。

## 強さの数の読み方

- `zhr_equiv` は、カナダの流星軌道レーダー（CMOR、29 MHz と 38 MHz）の数を、上の係数で ZHR に近い大きさに直したもの。**夜の群も昼間群も同じ物差し**（電波）。
- 目で見る ZHR とは違う。目で見る ZHR は大きな流星を数え、レーダーは小さな流星まで数えるため。ペルセウス座群は目では 100 を超えるが、この物差しでは 9（ふたご座群が 100）。電波で数えるときの目安として使う。
- 強さが空の群は「不明」（画面では `?`）。

## 作り直し

MDC の新しい版や、新しい報告が出たら、上のコマンドで作り直し、差分を見てから入れる。
