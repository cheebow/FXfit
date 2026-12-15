# Stretch の DSP の比較の測定結果

FXfit の Stretch（音程を保つ伸縮）に使う DSP を選ぶために、Rubber Band Library v4.0.0・Signalsmith Stretch 1.4.0・Bungee v2.4.39 を
同じ条件で比べたときの測定結果です（2026-12-08。判断は [`../DECISIONS.md`](../DECISIONS.md) の D-007）。FXfit は Rubber Band を使います。

測ったプログラムは [`../../tools/stretch-eval/`](../../tools/stretch-eval/)（製品のビルドには入らない、別の小さなプログラム）です。
依存を完全なコミットに固定し、素材はプログラムが合成するので、同じ手順で作り直せます（使い方はそのフォルダーの README）。
処理の時間とメモリーの値は、実行する Mac で変わります。

| ファイル | 中身 | 作り方 |
|---|---|---|
| `matrix.csv` | 全条件の測定値（素材 × ライブラリー × 倍率 × 移調。出力の長さ、終点、ピーク、周波数など） | `stretch_eval matrix` |
| `matrix-summary.md` | 上を素材ごとの表にまとめたもの | `summarize.py matrix.csv` |
| `perf.csv` | 処理の時間とメモリー | `stretch_eval perf <rb\|ss\|bg> <秒> <倍率> <半音>` |
| `threads.txt` | 同時の 4 インスタンスの結果が 1 つのときと同じか、繰り返して同じか | `stretch_eval threads` |
| `listening-index.tsv` | 聴き比べ用の WAV の一覧（長さとピーク）。WAV そのものは、このリポジトリーに入れていません | `stretch_eval listen <フォルダー>` → `summarize.py --index <フォルダー>` |

ライブラリーの略号: `rb` = Rubber Band、`ss` = Signalsmith Stretch、`bg` = Bungee。倍率は、目標の長さ ÷ 範囲の長さです。
