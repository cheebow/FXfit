# stretch-eval — タイムストレッチの DSP の比較

FXfit の Stretch の DSP を比べるための、製品とは別の小さなプログラムです。製品のビルドには入りません。
測定結果は [`../../docs/stretch-eval-results/`](../../docs/stretch-eval-results/)、判断は [`../../docs/DECISIONS.md`](../../docs/DECISIONS.md) の D-007 にあります。

## 比べるもの（どれも完全なコミットに固定）

| ライブラリー | 版 | コミット | ライセンス |
|---|---|---|---|
| Rubber Band Library | v4.0.0 | `1d95888bec3ae0a17c0c4af791810d5a63f6bc35`（FXfit と同じ） | GPL-2.0-or-later（または商用） |
| Signalsmith Stretch | 1.4.0 | `a670068d9aeb64913331d5cc29337b19a457a7df` | MIT |
| Signalsmith Linear（上の依存） | 0.6.4 | `de55e6a50ffcf6f8f43f649692d94691c7025151` | MIT |
| Bungee（Basic） | v2.4.39 | `61f52bf34be577d189d388772ddfa3696dee77d8` | MPL-2.0 |
| Eigen・PFFFT（Bungee のサブモジュール） | `c29c8001`・`02fe7715` | — | MPL-2.0（主）・BSD 系 |

使い方は FXfit の `StretchRenderer` と同じです。範囲の全体を、オフラインで目標のフレーム数に伸縮します。

- Rubber Band: オフライン、EngineFiner、ChannelsTogether。study → process で処理し、目標で打ち切って、実際の長さを使います。
- Signalsmith: `exact()` を使います。種は固定（12345）です。
- Bungee: 粒の API を使います。preroll で前に出る分を捨て、目標まで集めます。

## ビルドと実行

```sh
cmake -S tools/stretch-eval -B <ビルドのフォルダー> -DCMAKE_BUILD_TYPE=Release
cmake --build <ビルドのフォルダー>
<ビルドのフォルダー>/stretch_eval matrix > matrix.csv      # 全条件の測定
python3 tools/stretch-eval/summarize.py matrix.csv          # 表にまとめる
<ビルドのフォルダー>/stretch_eval listen <フォルダー>        # 聴取用の WAV
<ビルドのフォルダー>/stretch_eval perf <rb|ss|bg> <秒> <倍率> <半音>
<ビルドのフォルダー>/stretch_eval threads                    # 同時の 4 インスタンスと再現性
<ビルドのフォルダー>/stretch_eval render <lib> <素材> <倍率> <半音> <出力.wav>
```

- 手元の写しを使うときは `-DFETCHCONTENT_SOURCE_DIR_<RUBBERBAND|SIGNALSMITH_STRETCH|SIGNALSMITH_LINEAR|BUNGEE>=<フォルダー>` を付けます。上と同じコミットである必要があります。
- 素材はこのプログラムが合成します（第三者の音声は使いません）。48 kHz・ステレオです。
- WAV は 32 ビット float です。正規化・リミッティングはしません。
- 倍率は、目標の長さ ÷ 範囲の長さです（FXfit と同じ）。
