# FXfit: 開発の指示（AI のセッション向け。Claude Code は `CLAUDE.md` からこのファイルを読む）

FXfit: Tempo-Synced FX Sampler macOS 用のプラグイン（AU / VST3 / Standalone、種類 instrument）。CHEEBOW のプラグインシリーズの製品で、
シリーズの共有ライブラリー（CheebowAudioKit。公開版は CheebowAudioKit-Shared）の上に作る。無料のオープンソース（AGPL-3.0-or-later）。
このリポジトリーは公開されている。

## 最初に読むもの

1. `SPEC.md`（製品仕様の正本）
2. このファイル（規則）と `docs/DEVELOPMENT.md`（手順: ビルド、テスト、PluginLab、共有ライブラリーの更新、リリース）
3. `docs/DECISIONS.md`（判断の記録）

作業の前に `git status` と対象のコミットを確かめ、利用者の未コミットの変更を上書きしない。

## 製品固有の実装を置く場所

| 場所 | 置くもの |
|---|---|
| `src/engine/` | 再生エンジン（終点の同期、Original・Stretch・Repitch、Reverse、ボイス、補間）、Detect Onset・Peak、ホストの時間軸、サンプルの受け渡し。JUCE とプラグインの仕組みに依存させない。リアルタイムの約束（下）を守る |
| `src/plugin/Parameters.{h,cpp}` | パラメーターの表、状態の形式（ルート名・版） |
| `src/plugin/SampleLoader.{h,cpp}` | ファイル（WAV・AIFF）の読み込みとデコード、上限 |
| `src/plugin/StateContainer.{h,cpp}` | 状態の入れ物（`FXFT`: Kit の状態 + 元のファイルのバイト列）。JUCE に依存しない |
| `src/plugin/PluginProcessor.{h,cpp}` | エンジンと Kit の仕組みのつなぎ（MIDI、ホストの時間、パラメーターの読み取り、非同期の読み込み、状態の保存・復元と検証）。Kit の状態の仕組みは書き直さない |
| `src/ui/PluginEditor.{h,cpp}` | 画面のレイアウトと、製品のテーマ（製品名とアクセントの 2 色） |
| `src/ui/WaveformView.{h,cpp}` | 波形、START・END の印、ドロップ、空・読み込み中・エラーの表示 |
| `src/ui/TimelineView.{h,cpp}` | 再生タイムライン（表示だけ。終点の後ろの素材も） |
| `src/ui/Logo.{h,cpp}`、`assets/branding/`、`tools/branding/` | ロゴのマークとアイコン。シリーズの様式に合わせる（`docs/BRANDING.md`）。SVG は `tools/branding/make_assets.py`、PNG と `.icns` は `scripts/make_icons.sh` |
| `src/plugin/StretchRenderer.{h,cpp}` | Stretch の処理済みデータ（Rubber Band。FXtend から移植）と、それを作る低い優先度のスレッド |
| `tests/ProductTests.cpp`、`tests/P2Tests.cpp`、`tests/P3Tests.cpp`、`tests/P4Tests.cpp`、`tests/StateCompatTests.cpp`、`tests/SampleLevelTests.cpp`、`tests/TestSupport.h` | 製品のテスト（P1 の範囲と About、P2 の状態・受け渡し・競合・画面、P3 の Original・Detect・Stretch・評価・画面、P4 の Detect Peak と終点のフェード・範囲とサンプルの対応・複数のインスタンス、Fade In を足す前の状態の互換、大きすぎる値の素材の拒否と原本の保持、出力の異常の判定）。機能を足したら、テストを足す |
| `tests/pluginlab/` | PluginLab のシナリオ（VST3・AU）、サンプルを埋め込んだ状態の fixture（`fixtures/`。`make_fixtures.py` で作る）、その雛形のシナリオ（`templates/`） |

生成したときの仮の音源・Factory プリセット・共通プリセット管理は、P1 で外した（`docs/DECISIONS.md` の D-002・D-003）。
**FXfit は製品のプリセット機能を持たない**（利用者の決定）。共通プリセット管理基盤・共通ブラウザー・`.cheebowpreset`・`PresetConformance` を
使わない。DAW のプリセットは、ふつうの状態の保存で扱う。パラメーターは、下の互換性の規則の範囲でだけ変える（0.1.1 を公開した）。
意図して変えたら `tests/expected_parameters.txt` を作り直し（`docs/DEVELOPMENT.md`）、テストの期待値を直す。

## 共通基盤（Kit）から使うもの

製品の中で作り直さない。足りなければ、製品の中で回避の実装を作らず、何が足りないかを記録して利用者に伝える（Kit の変更は別の承認）。
`CMakeLists.txt` で固定して取得した CheebowAudioKit-Shared の側を、直接直さない（Shared は、保守者の開発リポジトリー CheebowAudioKit から
生成される）。

| 機能 | Kit の部品 |
|---|---|
| プラグインのターゲット、Dev / 製品版の識別子、識別子の台帳との照合 | `cheebow_add_plugin`（`CMakeLists.txt`） |
| ビルドの安全（自動コピーの禁止、依存の固定と照合） | `cmake/CheebowProductBuild.cmake` |
| パラメーター（APVTS の作成、表の定義） | `cheebow/audio/plugin/Parameters.h`、`ParameterDescriptor` |
| 状態の保存・復元（版、検証、移行）、ホストへの通知、状態のロック | `PluginState.h`、`ApplyScope.h`、`HostNotifier.h` |
| 共通 UI（テーマ、ノブ・選択、ヘッダー（プリセットの部分は出さない）、メーター、リサイズ、フォーカス、状態の 1 行） | `ui/Theme.h`、`Widgets.h`、`Header.h`、`Resize.h`、`Focus.h`、`Controls.h` |
| MIDI の読み取り（確保なし） | `plugin/MidiInput.h` |
| ファイルの安全な読み取り（FIFO・デバイス・上限を超えるものを読まない） | `SafeFile.h` の `readRegularFile` |
| テスト補助（信号の分析、確保の検出、パラメーターの記録） | `cheebow/testing/...` |

サンプルの読み込み・保持・波形・テンポ同期・伸縮は、共通基盤にない（製品のコード。FXtend から移植したものは出典を `docs/DECISIONS.md` に書く）。

## 互換性の規則

公開した版（0.1.1 以降）の DAW のプロジェクト（とホストのプリセット）が、同じ音・同じパラメーター・同じサンプルで開けることを保つ。

- **パラメーター**: ID・登録順・範囲・既定値・versionHint・選択肢を変えない。消さない・並べ替えない。足すのは末尾に、新しい versionHint で。
  `tests/expected_parameters.txt` が固定し、テストが比べる（意図した変更のときだけ作り直す）。
- **状態**: ルート名 `FXFIT_STATE` を変えない。形式を変えるときは `stateVersion` を上げ、古い版を読む移行を書き、テストを足す。
  パラメーターの部分（Kit の状態）が壊れている・新しすぎるなら、パラメーターは変えない（Kit が守る）。
- **状態の入れ物とサンプル**（D-004）: 入れ物 `FXFT`（版 1）の配置と、EXTRA の `sample` のキー（`fileName`、`bytes`、`sha256`、`frames`、
  `channels`、`sampleRate`、`start`、`end`）と意味を変えない。サンプルを復元できない状態では、**前のサンプルを鳴らさない**（無音にしてエラーを出す）。
  大きすぎる値だけが理由のときは、原本（`WithheldSample`）を持ち、保存で書き戻す。オーディオスレッドに渡さない（`docs/DECISIONS.md` D-017）。
  上限（入れ物 128 MiB、Kit の部分 1 MiB）は、読み込みの上限と揃えてある。
- **音**: DSP の変更で、保存したプロジェクトの音（終点の位置を含む）を意図せず変えない。変わるなら、その事実と理由を `docs/DECISIONS.md` に書く。

## 変更してはいけない識別子

`plugin.json` が正本（生成のときに一度だけ書いた）。`CMakeLists.txt` とテストが同じ値を持つ。

| 識別子 | 値 |
|---|---|
| 製品名 | `FXfit`（Dev 版は `FXfit Dev`） |
| Bundle ID | `info.cheebow.fxfit`（Dev 版は `info.cheebow.fxfit.dev`） |
| AU / VST3 の製造者コード | `Chbw` |
| AU / VST3 のプラグインコード | `Fxft`（Dev 版は `Fxfd`）。VST3 のクラス ID はこのコードから作られる |
| AU の種類 | `aumu` |
| 状態のルート名 | `FXFIT_STATE` |

識別子は、シリーズの台帳に登録済み（登録のない識別子は、配布用ビルドが断る）。

## リアルタイムとスレッドの約束

- オーディオスレッド（`processBlock`、`src/engine/`）: ヒープの確保、ロック、ファイル I/O、ログ、UI の呼び出しをしない。必要なものは
  `prepareToPlay` で用意する。テスト（`processBlock does not allocate`）が確かめる。
- サンプルの読み込みとデコード（波形の概形も）はワーカーのスレッド。オーディオスレッドへは `SampleHandoff` で渡す: ハザードポインター
  （ブロックの先頭で確かめたサンプルと、ボイスが持つサンプルを欄に書く）。古いサンプルは、どの欄にもなくなってから、オーディオスレッドの外で解放する
  （ブロックの数で決めない。D-004）。オーディオスレッドの側は、確保・ロック・待ちをしない。
- 状態の保存・復元はどのスレッドからでも（オーディオスレッドを除く）。検証とデコードはロックの外、適用は `ApplyScope` の中。
  ロックの順は 状態のロック → 読み込みのロック → 受け渡しのロック。復元は、それより前に頼まれた読み込みの結果を捨てる（復元が勝つ）。

## 日常の開発

1. 枝を作る（`main` へ直接コミットしない）。小さな単位で、テスト → 実装 → ビルド → 回帰テスト。
2. ビルドとテストは `docs/DEVELOPMENT.md`。**自動コピーは常に OFF**。検証のコマンドは空の `HOME`・`CFFIXED_USER_HOME`・`TMPDIR` で
   実行する（保守者の道具 `scripts/kit.sh check` がそうする）。
3. 変更に合った深さで検証する（下）。
   ビルドのフォルダー（`build*/`）は、消しても何も失わない一時領域にする。残す配布物・検証の証跡を置かない（保守者は CheebowAudioKit の `artifacts/`・`evidence/` に置く）。安全に再利用できるビルドは再利用し、作業の終わりに不要なものを消す。
4. コミット、push、CI。合格したら `main` へ統合（どれも利用者の指示・承認の範囲で）。
5. 判断と互換性への影響は `docs/DECISIONS.md` に書く。失敗と未実施を隠さない。実行していない検証を確認済みと書かない。

## 検証の深さ

| 深さ | いつ | すること |
|---|---|---|
| Quick | 通常の変更 | 差分と影響範囲の確認、arm64 のビルド、変更箇所に関係するテスト（`scripts/kit.sh check quick`） |
| Standard | DSP、パラメーター、状態の復元、ファイル管理、RT 処理に触れた | 必要なものだけ: 全テスト、pluginval、x86_64、PluginLab。選んだ理由と省いた理由を書く |
| Deep | 正式リリースの前 | 全テスト、両アーキテクチャー、pluginval 強さ 10、配布用ビルドの検証、PluginLab、auval |

- 先送りしない: データの消失、互換性（上の規則）、RT 安全性は、その変更の工程で確かめる。
- 自動検証（製品のテスト、PluginLab、pluginval）で確かめられることを、手動確認に回さない。手動確認は実際の DAW でしか確かめられない重要なものだけ。

## 利用者の承認が要る操作

- commit・push・`main` への統合・枝の削除（指示の範囲を超えて行わない）。force push はしない。
- 署名、公証、インストール（プラグインのフォルダーへのコピーを含む）、リリースのタグ、GitHub Release、製品ページ。
- 共有ライブラリーの版の固定・更新、共通基盤の変更、依存（JUCE など）の版の変更、識別子の台帳への登録。

## 公開リポジトリーへの注意

- 開発者の手元の絶対パス、開発リポジトリーの内部の文書の中身、署名・公証の情報、個人の情報を、コード・文書・コミットのメッセージ・CI に書かない。
- 一般の開発者が、このリポジトリーと公開の依存（固定した CheebowAudioKit-Shared、JUCE、Rubber Band Library）だけでビルドできる状態を保つ。
  製品のビルドとテストに、Private のリポジトリー（保守者の道具 `scripts/kit.sh`）を必要とする変更をしない。
