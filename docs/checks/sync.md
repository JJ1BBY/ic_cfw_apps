# 元の作業場所（クリーンルーム、非公開）との同期の記録

このリポジトリの SDK、常駐部、設定ファイル、組み立ての道具、アプリは、非公開のクリーンルームのリポジトリ（JJ1BBY/ic705-cleanroom）の main から写し、公開のための直しをしたものです。変更は、まずクリーンルームの main に入れ、ここへは main から取り込みます（持ち主の決定、2026-12-20。ここを直接変えない）。

## 取り込んだ main

| 日時 | クリーンルームの main | したこと |
| --- | --- | --- |
| 2026-12-20 08:2x（S1） | d0b3b85（APRS を AFSK.ICL で、PR #18 の IC-7300 の POWER の長押しを含む） | 最初の写し。S1 のコミットの文には bc5fa48 と書いたが、誤り（写したときの手元の main は d0b3b85 だった。ファイルの中身で確かめた） |
| 2026-12-20 10:2x | b4ed1c8（PR #19：AFSK の周波数、日本のバンドプランだけ） | 公開する道のファイルで d0b3b85 から変わった 3 つ（APRS のカードの説明、MAHJONG の MJREADME.TXT、牌の道具）を当てた。notes への参照 1 か所を外した |
| 2026-12-20 12:3x | e37149a（PR #20：IC-7300 で MSK144・METEOR・FT8 を動かす口） | 公開する道のファイル 11 個を当てた（core/models.toml、core/profiles/7300-1.43.toml、mods/ft8・meteor・msk144、sdk/src/runtime.c、tools/ic705mod/harness.py・split.py、tests/test_ic705mod.py）。当たらなかった 5 か所（notes への参照を外した行の近く）は手で当てた。新しい行の notes への参照を外した。設定ファイルの、持ち主の取扱説明書のファイルの置き場所を言い換えた。AICW の設定、notes/、エミュレーターの試験（emu_unicorn/）は取り込まない。README の IC-7300 の表と組み立ての例を直した |
| 2026-12-20 16:0x | e2592aa（PR #21：IC-7300 の版の表示、プリセットと［FT8］ボタン、本体のコールサイン、麻雀の FM の卓だけ） | 公開する道のファイル 7 個を当てた（core/models.toml、core/profiles/7300-1.43.toml、mods/ft8 の 2 つ、mods/mahjong の 2 つ、sdk/src/runtime.c）。当たらなかった 5 か所（notes への参照を外した行の近く）は手で当てた。新しい行の notes への参照を外した。版の表示の照合を、IC-705 と同じく番地だけにした（命令の文を入れない）。README の FT8 と MAHJONG の IC-7300 の項を直した |
| 2026-12-20 18:4x | 8e27fcb（PR #22〜#24：カードの組の記録、emu_unicorn の試験のファイル 3 つのライセンスの印） | 変わった 4 つのファイル（notes/hardware-checklist.md、emu_unicorn/emutests の 3 つ）は、どれもここに入れていない道のもの。当てるものはない |
| 2026-12-21 11:0x | dbaa20a（PR #25：帯を出すかの判定を、画面の背景の色と比べる。IC-7300 の表示タイプ B（青い背景）で帯が出なかった） | 公開する道のファイル 6 個を当てた（sdk/include/ic705.h、mods/ft8・meteor・msk144・acars・aprs）。すべてそのまま当たった。新しい行に notes への参照はない。AICW・AICW TEST（ここにない）と notes/ は取り込まない |
| 2026-12-21 18:0x | 5c68b63（PR #26〜#28：IC-7300 を IC-705 と同じに（本体の文字、画面の保存、画面が消えない、CW のピッチ、電源を切るとモジュールを外す、POWER の長押しの切り替えのあとすぐ再起動、CW のキーヤー、ダイヤルの隠し方）、麻雀を選び直すと閉じる、動いている途中で読む部品（.ICP）） | 公開する道のファイル 14 個を当て、部品の見本 mods/examples/part-demo を足した。当たらなかった所（notes への参照を外した行の近く、7 ファイル）は手で当てた。新しい行の notes への参照を外した（20 か所）。AICW TEST、エミュレーターの試験、notes/ は取り込まない |
| 2026-12-21 19:0x | 8d7f73d（PR #29：カードの組 1.43B.11・1.40B.11 と、IC-7300 の実機でダイヤルが隠れることの記録） | 変わったファイル（notes/hardware-checklist.md）は、ここに入れていない道のもの。当てるものはない |

b4ed1c8 の時点で、公開するファイル 293 個を main と比べた：同じ 140、コメントと notes への参照だけ違う 122、公開のために変えた 21（S2〜S5 の直し：DAT の扱い、印、版の表示、ライセンス、データの道具のフォルダー、試験）、ここで新しく足した 10。

## 次に取り込むときの手順

1. クリーンルームで、前に取り込んだ commit から main までの差分を、公開するファイルだけについて取る（`git diff <前> origin/main -- <公開する道>`）。
2. ここに当てる（`git apply`）。当たらない所は、公開のための直し（docs/checks/copyright.md の 2 節）と同じ考えで手で直す。
3. 新しく入った行の `notes/` と `PROVENANCE.md`（クリーンルームの出典の記録）への参照を外す（その行だけを直す）。出典は、規格や頁の名前を直接書く。
4. 設定ファイル（`core/profiles/*.toml`）に、ファームの文字、命令の文、画面の文が新しく入っていないかを見る（docs/checks/copyright.md の 1 節の調べ方）。
5. クリーンルームと同じ入力で組み立て、出力がバイトまで同じことを確かめる。公開のエミュレーターで `verify`。
6. この表に 1 行足す。

e37149a の取り込みで確かめたこと（2026-12-20）：
- 組み立てた物が、クリーンルームの物とバイトまで同じ：IC-705 の 10 のアプリの組（.ICM、AFSK.ICL、LIST.TXT、program、flash_b、part_a、仕上げた DAT）、IC-7300 の FT8・MAHJONG・METEOR・MSK144 の組（.ICM、AFSK.ICL、LIST.TXT、mod.dat、flash_a）。違うのは .elf、.map、report.json（ファイルの置き場所の名前）だけ。
- 道具の試験：92 項目合格。
- IC-7300 のアプリの試験（クリーンルームの emu_unicorn/emutests/test_apps7300.py、同じ物を組み立てて動かす）：4 項目合格（12:41〜12:46）。
- IC-705：この PC の鍵で 10 のアプリの組を組み立て、公開のエミュレーター（速い Unicorn、IC705_UNICORN=patched）で verify：133 項目すべて合格（13:00〜13:05）。カードのデータは、このリポジトリの道具で作った物。

e2592aa の取り込みで確かめたこと（2026-12-20）：
- 組み立てた物：IC-7300 と IC-705 の FT8・MAHJONG・METEOR・MSK144 の組（同じ鍵、同じ DAT）。.ICM、AFSK.ICL、LIST.TXT、part_a はバイトまで同じ。常駐部（program、flash、mod.dat）は、版の文字の組み立てごとの 4 桁（`dev.xxxx`）の 2 バイトだけ違う。
- 道具の試験：92 項目合格。
- IC-7300 の試験（クリーンルームの emu_unicorn/emutests、取り込んだ中身と同じ main）：test_res7300 6、test_side7300 1、test_apps7300 5、test_afsk7300 4 が合格。公開のエミュレーターでの verify は、今回は流していない。

dbaa20a の取り込みで確かめたこと（2026-12-21）：
- 組み立てた物：IC-7300 の FT8・MAHJONG・METEOR・MSK144 の組と、IC-705 の FT8・MAHJONG・METEOR・MSK144・ACARS・APRS の組（同じ鍵、同じ DAT）。.ICM と AFSK.ICL は、クリーンルームのカードの組（1.43B.09、1.40B.09）とバイトまで同じ。LIST.TXT は入れたアプリの数が違うので違う。
- 道具の試験：92 項目合格。
- 公開のエミュレーターでの verify は、今回は流していない。

5c68b63 の取り込みで確かめたこと（2026-12-21）：
- 足した行（1,033 行）を docs/checks/copyright.md の 1 節の式で見た：B・H・V・Q・I は 0。
- 組み立てた物（同じ鍵、同じ DAT）：IC-7300 の FT8・MAHJONG・METEOR・MSK144・PARTDEMO の組、IC-705 の FT8・MAHJONG・METEOR・MSK144・ACARS・APRS の組、IC-705 の MSK144・PARTDEMO の組。.ICM、.ICP、AFSK.ICL、LIST.TXT が、クリーンルームの物とバイトまで同じ。
- IC-705 で、部品を使うモジュール（PARTDEMO）と MAHJONG を同じ組に入れると、部品の仕組みで常駐部が約 1 KB 大きくなり、MAHJONG が 1,000 バイトあふれる（クリーンルームも同じ）。麻雀を部品に分ければ収まる見込み。
- 道具の試験：92 項目合格。
- 公開のエミュレーターでの verify は、今回は流していない。
