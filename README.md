# FXfit

**Tempo-Synced FX Sampler — Drop. Fit. Done.**

FXfit は、効果音のサンプルを曲のテンポに合わせて「ぴったり終わらせる」ための macOS 用プラグイン（AU / VST3 / Standalone）です。
Riser・Reverse Cymbal・Impact の前の吸い込みなどのサンプルを 1 つ読み込み、長さ（1/4〜8 小節）を選んで MIDI ノートを置くと、
ノートの位置から選んだ長さの終点で、音がちょうど終わります。無料のオープンソースソフトウェアです。

- 3 つのモード: **Original**（元の速さのまま。待つ・先頭を切ることで終点に合わせる）、**Stretch**（音程を保って伸縮。Pitch ±12 半音）、**Repitch**（速さと音程を一緒に変える）
- 波形の上で START・END を決める。Detect Onset・Detect Peak で、印をワンクリックで動かす。Reverse（逆再生）
- 実際に鳴る区間・待ち・切り詰めが分かる再生タイムライン。Original で先頭が切れるときの Fade In
- 読み込んだ音声は DAW のプロジェクトに保存される（元のファイルがなくても復元できる）
- WAV・AIFF（モノラル・ステレオ）

製品ページ: <https://cheebow.info/AudioPlugins/fxfit/>　使い方: [ユーザーガイド](docs/USER_GUIDE.md)　変更の履歴: [リリースノート](docs/RELEASE_NOTES.md)

CHEEBOW のプラグインシリーズ（FMLUME・POLYBRISK・SONOVEIL・FXtend）の 1 つです。効果音そのものをシンセで作るなら FXtend、
手持ちのサンプルをテンポに合わせて鳴らすなら FXfit、という使い分けです。

## インストール

[最新のリリース](https://github.com/cheebow/FXfit/releases/latest) からインストーラー（`.pkg`）をダウンロードして開き、画面の案内に沿って進めてください。
VST3、Audio Unit、スタンドアロンアプリの中から、入れたいものを選べます。

- macOS 12 以降
- Apple Silicon と Intel（Universal）。Intel は、Apple Silicon の Rosetta 2 で自動テストしていますが、実機ではまだ試せていません。

インストールされる場所:

```text
/Library/Audio/Plug-Ins/VST3/FXfit.vst3
/Library/Audio/Plug-Ins/Components/FXfit.component
/Applications/FXfit.app
```

インストールの後、DAW がプラグインを自動で認識しないときは、DAW のプラグインの再スキャンを行ってください。

### アンインストール

上の 3 つ（入れたものだけ）を削除します。スタンドアロンアプリを使った場合は、その設定（オーディオの入出力の設定と、最後の状態）の
ファイルも削除できます。

```text
~/Library/Application Support/FXfit.settings
```

プラグインは、ほかの場所にファイルを作りません（読み込んだ音声は、DAW のプロジェクトの中に保存されます）。

## 既知の制限

- Stretch は、アタックが少しにじみ、ピークの位置が数 ms 前後することがあります。伸縮の倍率が 0.25〜8 倍の範囲の外では鳴りません（画面に表示します）。
- Original は、鳴っている途中でテンポが変わると、終点より少し前に終わるか、終わりが少し切れることがあります。
- プリセットの機能はありません（DAW のプリセットとプロジェクトの保存を使います）。
- Intel Mac の実機と Logic Pro では確認していません。

## ソースからビルドする

公開されているリポジトリーだけでビルドできます。作者の非公開のリポジトリーや、手元の環境は要りません。

**必要なもの**: macOS と Xcode（Command Line Tools を含む。できるプラグインは macOS 12 以降が対象です）、CMake 3.25 以降、Git、
ネットワーク接続（最初の構成で依存を取得します）。

```sh
git clone https://github.com/cheebow/FXfit.git
cd FXfit
cmake -S . -B build/out -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DCHEEBOW_COPY_PLUGIN=OFF -DCHEEBOW_DEV_IDENTITY=OFF
cmake --build build/out --parallel
ctest --test-dir build/out --output-on-failure
```

- できるもの（`build/out/FXfit_artefacts/Release/` の下）: `VST3/FXfit.vst3`、`AU/FXfit.component`、`Standalone/FXfit.app`。
  DAW で使うときは、VST3 と AU を自分で `~/Library/Audio/Plug-Ins/VST3`・`~/Library/Audio/Plug-Ins/Components` へコピーします。
- `-DCHEEBOW_COPY_PLUGIN=OFF` は、ビルドしたプラグインをプラグインのフォルダーへ自動でコピーしないための指定です（既定も OFF です）。
  オプションは 1 つずつ別の引数で渡してください。
- `-DCHEEBOW_DEV_IDENTITY=OFF` を付けないと、インストーラーで入れた FXfit と並べて使える、別の名前と識別子の「FXfit Dev」ができます
  （開発用。`cmake --preset dev` はこちらを作ります）。
- インストーラー（Universal の `.pkg`。署名なし）は `scripts/package.sh` で作れます（`build/dist/package/` にできます）。
  配布するものと同じ手順で、署名と公証だけが違います。

**依存**（構成のときに、固定した版を自動で取得して照合します。このリポジトリーには入っていません）

| 依存 | 固定している版 | ライセンス |
|---|---|---|
| [JUCE](https://github.com/juce-framework/JUCE) | 9.0.6（コミット `654bdbc7a9db0dae90849b44abe91f339e9f0768` のアーカイブ。SHA-256 と中身のハッシュを照合します） | AGPLv3（JUCE のデュアルライセンスのうち） |
| [Rubber Band Library](https://github.com/breakfastquay/rubberband) | 4.0.0（タグ `v4.0.0` が指すコミット `1d95888bec3ae0a17c0c4af791810d5a63f6bc35` のアーカイブ。SHA-256 と中身のハッシュを照合します） | GPL v2 以降（FXfit は GPL v3 の条件で使います） |
| [CheebowAudioKit-Shared](https://github.com/cheebow/CheebowAudioKit-Shared) | 0.16.0（`CMakeLists.txt` の `FXFIT_KIT_SDK_COMMIT` の完全なコミット SHA。取得した中身を、同梱の `SDK-MANIFEST.json` と照合します） | AGPL-3.0-or-later |

CheebowAudioKit-Shared は、CHEEBOW のプラグインシリーズの共有ライブラリーです。

**配布しているインストーラーに対応するソース**: 各リリースのタグ（`v<版>`）のコミットが、そのインストーラーのソースです（同じコミットが、
プラグインの About の画面にも出ます）。依存は上の表の固定したコミットです。各リリースには、FXfit と依存のソースを 1 つにまとめた
アーカイブ（`FXfit-<版>-source-with-dependencies.tar.gz`。`scripts/source_archive.sh` で作ったもの）も載せています。

## 開発者向け

- 製品の仕様: [`SPEC.md`](SPEC.md)
- 開発の規則（AI のセッションを含む）: [`AGENTS.md`](AGENTS.md)（Claude Code は [`CLAUDE.md`](CLAUDE.md) から読む）
- 開発の手順（ビルド、テスト、検証、依存の更新、リリース）: [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md)
- 判断の記録: [`docs/DECISIONS.md`](docs/DECISIONS.md)
- Stretch の DSP の比較のプログラムと結果: [`tools/stretch-eval/`](tools/stretch-eval/)、[`docs/stretch-eval-results/`](docs/stretch-eval-results/)

```sh
cmake --preset dev               # build/dev に構成（"FXfit Dev"、arm64、自動コピーなし）
cmake --build --preset dev       # プラグインとテスト
ctest --preset dev               # テスト
```

## ロゴとアイコン

ロゴとアイコン（`assets/branding/`）は、`tools/branding/make_assets.py` と `scripts/make_icons.sh` で作っています（[`docs/BRANDING.md`](docs/BRANDING.md)）。
「FXfit」という名称について、商標の調査は行っていません。

## ライセンス

Copyright (C) 2026 CHEEBOW

GNU Affero General Public License v3.0 or later（[`LICENSE`](LICENSE)）。無保証です。使っているソフトウェアとそのライセンスは
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)、ライセンスの全文は [`LICENSES/`](LICENSES/) にあります。
