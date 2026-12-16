# FXfit: 開発の手順

規則は [`../AGENTS.md`](../AGENTS.md)。ここは手順だけ。一般の開発者は、このリポジトリーと公開の依存だけでビルドとテストができる（§1〜§3）。
保守者の環境では、`scripts/kit.sh` で、開発リポジトリー CheebowAudioKit（Private）の道具（検証・PluginLab・リリース）を使う。
その詳しい手順は `scripts/kit.sh doc` が示す文書で、ここには写さない。

## 1. 共有ライブラリー（CheebowAudioKit）

- この製品は、シリーズの共有ライブラリーの公開版 CheebowAudioKit-Shared（公開リポジトリー）の完全なコミットを、`CMakeLists.txt` で
  固定して使う（`FXFIT_KIT_SDK_VERSION`・`_KIT_SDK_COMMIT`・`_KIT_SOURCE_COMMIT`）。**今の固定は 0.16.0**。構成のときに、固定した
  コミットを取得して中身を確かめる（構成の記録は `<ビルド>/fxfit-kit-source.txt` の `kind=sdk`）。共有ライブラリーの側を、
  このリポジトリーの中で直さない・写さない。
- このリポジトリーと公開の依存（CheebowAudioKit-Shared、JUCE 9.0.6、Rubber Band Library v4.0.0）だけでビルドできる。
  `CMakeLists.txt` は、Shared を取り込む前に `CHEEBOW_KIT_WITH_PLUGIN_BUILD` を `ON` にする（Shared 0.16.0 からの、プラグインの
  標準の組み立てとテスト補助の選択肢）。
- 手元の開発リポジトリー（CheebowAudioKit、Private）は、保守者が共有ライブラリーと一緒に変えるときにだけ使う:
  `-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<フォルダー>`（自動では探さない。構成が、手元のものを使っていると表示する）。
  その場所は、そのビルドフォルダーの CMake のキャッシュに残る。固定した Shared へ戻すときは、新しいビルドフォルダーで構成する
  （または `-UFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT`）。配布用ビルドは、手元の Kit（キャッシュに残ったものを含む）を断る。
- 生成に使った Kit のコミットは `plugin.json` の `generated.kitCommit`（記録。固定ではない）。
- 固定の更新（Shared の新しい版）: 利用者の承認を得て、この製品だけを上げる（全製品を一斉に更新しない）。保守者の手順は
  `scripts/kit.sh doc` が示す文書。手元の Kit の変更を試すのは `scripts/kit.sh check quick --kit local`。

## 2. ビルド

| 目的 | コマンド |
|---|---|
| 開発（手元） | `cmake --preset dev` → `cmake --build --preset dev`（`build/dev`。"FXfit Dev"、arm64、自動コピーなし） |
| 検証（保守者） | `scripts/kit.sh check quick`（Kit の側のビルドフォルダーにビルドし、テストを書き込みを制限して実行する。前後でインストール済みのプラグインとユーザーデータを比べる） |
| テストだけ | `cmake --build --preset dev --target fxfit_tests` |

- **自動コピーは常に OFF**（`CHEEBOW_COPY_PLUGIN=OFF`）。CMake の引数は 1 つずつ別に渡す（複数の `-D` を 1 つの文字列にしない）。
  ビルドの前に `CMakeCache.txt` に `CHEEBOW_COPY_PLUGIN:BOOL=OFF` があることを確かめる。DAW で試すためにコピーするのは、
  利用者の承認を得た開発用ビルドだけ（Dev 版だけがコピーできる）。
- 共有ライブラリー（§1）と JUCE（9.0.6）・Rubber Band（v4.0.0）は、固定した版を、構成のときに取得する（ネットワーク接続が要る）。取得済みの JUCE を使うなら `-DFETCHCONTENT_SOURCE_DIR_JUCE=<同じコミットのチェックアウト>`。
- 成果物: `<ビルド>/FXfit_artefacts/Release/{AU,VST3,Standalone}/`。

## 3. テスト

- `ctest --preset dev`（または `scripts/kit.sh check quick`）。テストは `tests/ProductTests.cpp`（P1 の範囲）、`tests/P2Tests.cpp`（状態・受け渡し・競合・画面）、
  `tests/P3Tests.cpp`（Original・Detect・Stretch・評価の測定値（ログに出る）・画面）、`tests/P4Tests.cpp`（Detect Peak と終点のフェード、範囲とサンプルの対応、複数のインスタンスの Stretch、補間の表）、
  `tests/StateCompatTests.cpp`（旧ステートの互換: Fade In を足す前の状態を、PluginLab の VST3 の fixture から取り出して読む。D-011）、
  `tests/SampleLevelTests.cpp`（大きすぎる値の素材の拒否、原本の保持、出力の異常の判定。D-017）。
  CTest の `fxfit_tests`。一時ファイルは `TMPDIR` の下に作り、最後に消す。
- パラメーターの表を意図して変えたら: `FXFIT_UPDATE_EXPECTED=1` を付けてテストを 1 回実行し、`tests/expected_parameters.txt` の
  差分を確かめてからコミットする（公開したので、既存の行は変えない。足すのは末尾だけ。`AGENTS.md` の互換性の規則）。
- 画面の確認: `FXFIT_SNAPSHOT_DIR=<フォルダー>` を付けてテストを実行すると、画面を PNG に書き出す。
- 終点の精度: テストのログの `endpoint:` の行に、測った誤差（サンプル）を出す。
- FXfit は製品のプリセット機能を持たないので、プリセットの共通テスト（`PresetConformance`）は使わない。
- サニタイザー（スレッドと寿命に触れたとき）: 別のビルドフォルダーで、テストだけを作って実行する。自動コピーが OFF であることを
  `CMakeCache.txt` で確かめる。サニタイザーは `malloc` を置き換えるので、確保の計測の陽性対照（`the allocation measurement works`）だけは
  不合格になる（計測できないことの表示。確保がないことは通常のビルドで確かめる）。

  ```sh
  cmake -S . -B build/tsan --preset dev -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      "-DCMAKE_CXX_FLAGS=-fsanitize=thread -g" "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread"
  cmake --build build/tsan --target fxfit_tests
  # ASan・UBSan: -fsanitize=address,undefined -fno-omit-frame-pointer -g（build/asan）。実行は空の HOME などで（§4）
  ```

## 4. PluginLab と pluginval（保守者の環境）

インストールせずに、ビルドしたプラグインを検証する。PluginLab は保守者の道具で、実行ファイルの場所は `scripts/kit.sh pluginlab-path` が出す
（なければ Kit の側で作る）。PluginLab は自分で書き込みを制限するので、空の `HOME`・`CFFIXED_USER_HOME`・`TMPDIR` で直接実行する。

```sh
X=$(scripts/kit.sh pluginlab-path)
ART=<ビルド>/FXfit_artefacts/Release
E=$(mktemp -d)                       # 空のフォルダー (HOME など)
env -i PATH=/usr/bin:/bin HOME=$E/home CFFIXED_USER_HOME=$E/home TMPDIR=$E/tmp/ \
    "$X" run tests/pluginlab/vst3.json --plugin-root "$ART" --out <新しいフォルダー>
env -i PATH=/usr/bin:/bin HOME=$E/home CFFIXED_USER_HOME=$E/home TMPDIR=$E/tmp/ \
    "$X" run tests/pluginlab/au.json --plugin-root "$ART" --out <新しいフォルダー>    # AU を作る構成のとき
```

AU は、子プロセスの中だけで登録して読む（インストールしない）。同じ識別子の AU がシステムに登録済みなら、PluginLab は断る。

- シナリオ（`tests/pluginlab/`）: `p3-` のケース（Original の待ち・切り詰め・Reverse、Stretch・Pitch・Reverse のオフラインの処理。
  PluginLab はオフラインの処理として実行するので、Stretch は処理済みデータを待って鳴る）。サンプルなしの範囲（生成と破棄、レイテンシー 0、ノートを受けても無音、状態の往復、ブロックの切り方と
  サンプルレート、パラメーターが届くこと、長い SysEx）と、`p2-` のケース（サンプルを埋め込んだ状態の復元、START・END、Reverse、
  終点、MIDI のオフセット、再生中の入れ替え、不正な状態）。`d011-` のケース（Fade In: 旧ステートで 0 %、切り詰めたときのフェードイン、
  Reverse、切り詰めないときは効かない、保存と復元、0 % で旧と同じ音）。Dev 版の識別子を期待する。
- fixture（`tests/pluginlab/fixtures/{vst3,au}/*.state`）: PluginLab はファイルを渡せないので、サンプルを埋め込んだ状態を `loadState` で渡す。
  **今の fixture は Fade In を足す前の形式で、旧ステートの互換の基準にも使う**（`tests/StateCompatTests.cpp`、`d011-` のケース）。作り直すと
  その基準が失われるので、作り直すときは今のものを別の名前で残す。作り直すのは、状態の形式や fixture の素材を変えたときだけ:
  1. `FXFIT_WRITE_FIXTURES=<フォルダー>` を付けてテストを実行する（素の状態 `*.fxfitstate` を書く。P2 の分と P3 の `p3-*`）。
  2. `tests/pluginlab/templates/{vst3,au}.json` を PluginLab で実行する（ホストの形式の包みの雛形。`output/state/template.bin`）。
  3. `python3 tests/pluginlab/make_fixtures.py --raw <1> --vst3-template <2 の VST3> --au-template <2 の AU> --out tests/pluginlab/fixtures`
- PluginLab のトランスポートは既定で再生中で、ケースの中で進み続ける。同じ音を比べるケースでは、インスタンスごとに位置を 0 に戻す
  （ホストの位置が違うと、四分音符の位置から求める再生位置の丸めが変わり、1e-12 程度の差が出る）。
- 出力先（`--out`）と空のフォルダーは `/tmp` の下に置かない（`/tmp` と `/private/tmp` の違いで隔離の照合に失敗し、プラグインを読まない）。
- 公開版との比較（音・状態・パラメーター）の基準は、公開した版から採り、保守者の側（開発リポジトリー）に置く。手順は
  `scripts/kit.sh doc` が示す文書。公開版から採った基準は書き換えない。
- pluginval: `scripts/kit.sh check standard --items pluginval`（VST3、強さ 5。Deep は 10）。

## 5. 依存の更新

- Rubber Band（Stretch）は `CMakeLists.txt` の固定（v4.0.0 の完全なコミットとハッシュ）で取得する。FXtend と同じ固定。手元の同じコミットの
  ソースがあれば `-DFETCHCONTENT_SOURCE_DIR_RUBBERBAND=<フォルダー>` で使える（中身はハッシュで照合される）。
- JUCE: `CMakeLists.txt` の `FXFIT_JUCE_*` の 4 つ（版、コミット、アーカイブの SHA-256、中身のハッシュ）を、共有ライブラリーと
  同じ固定に合わせる。JUCE のソースは変えない。保守者の手順は `scripts/kit.sh doc` が示す文書。
- JUCE の音声コーデックのうち FLAC・Ogg Vorbis・Opus は、ビルドから外している（`JUCE_USE_FLAC=0`・`JUCE_USE_OGGVORBIS=0`・
  `JUCE_USE_OPUS=0`。FXfit が読むのは WAV と AIFF だけ）。
- 依存の版の変更は、利用者の承認が要る（`AGENTS.md`）。
- 依存を足すときは、理由・ライセンス・固定した版（完全なコミットとハッシュ）を `docs/DECISIONS.md` と `THIRD_PARTY_NOTICES.md` に書く。

## 6. リリース

FXfit は公開済みの製品（初回の正式公開の版は 0.1.1）。配布は GitHub Releases（https://github.com/cheebow/FXfit/releases）の
インストーラー（.pkg）。製品ページは https://cheebow.info/AudioPlugins/fxfit/ 、ユーザーガイドは
https://cheebow.info/AudioPlugins/fxfit/guide.html 。

リリースは、保守者の環境で、利用者の承認を得て行う。保守者の道具（`scripts/kit.sh check …`・`scripts/kit.sh release …`）の
詳しい手順は、`scripts/kit.sh doc` が示す文書。

1. 版を上げる（`CMakeLists.txt` の `project(FXfit VERSION …)`）。利用者に見える変更を `docs/RELEASE_NOTES.md` に書く。
2. 枝 → CI（`.github/workflows/build.yml`。公開リポジトリーだけでビルドとテスト）→ `main` へ統合。
3. Deep の検証（`AGENTS.md` の「検証の深さ」）。
4. 配布用ビルド（`scripts/package.sh`。固定した Shared だけを使う。製品版の識別子、Universal、シリーズと同じ pkg の形式）→
   リリース候補の検証（テスト、pluginval、PluginLab）。
5. 承認の後: 署名・公証（`scripts/package.sh` の `SIGN_APP`・`SIGN_PKG`・`NOTARY_PROFILE`）→ 配布物の検証 → 利用者がインストール →
   インストールの後の確認（auval を含む）→ 必要最小限の実際の DAW の確認 → 公開（タグ、GitHub Release、製品ページとユーザーガイド）。

- PluginLab のシナリオ（`tests/pluginlab/`）は Dev 版の識別子を期待する。リリース候補（製品版の識別子）は、そのままでは
  このシナリオで読めない。
- 識別子は、シリーズの台帳に登録済み（登録のない識別子は、配布用ビルドが断る）。
- 既存のタグ・Release・公開したインストーラーを消したり上書きしたりしない。

Stretch の DSP の比較のプログラムは `tools/stretch-eval/`（製品のビルドに入らない。使い方は同じフォルダーの README。測定結果は
`docs/stretch-eval-results/`）。

## 7. 署名なしのインストーラー（自分の Mac で試す）

`scripts/package.sh` は、何も指定しなければ、署名なしのインストーラーを作る。その Mac で試すには十分だが、ほかの Mac へ移したものは
Gatekeeper が止める（配布するものは、署名・公証して作る。§6）。

```sh
git status                      # 作業ツリーがコミット済みで、変更がないこと (配布用ビルドの構成が確かめる)
scripts/package.sh              # 固定した CheebowAudioKit-Shared から作る。build/dist/package/FXfit-<版>-macOS.pkg
```

- 製品版の識別子（`FXfit`、`Fxft`、`info.cheebow.fxfit`）、Universal（arm64・x86_64）の VST3・AU・Standalone。公開しているインストーラーと
  同じ場所（`/Library/Audio/Plug-Ins/VST3`・`Components`、`/Applications`）へ入り、同じものを置き換える。
- インストールは利用者が行う（pkg を開く。管理者のパスワードが要る）。

### 保守者用: 手元の開発リポジトリーの共有ライブラリーで作る（`FXFIT_LOCAL=1`、D-008）

共有ライブラリーと一緒に変えたものを、自分の Mac で試すためのモード。固定した Shared でなく、手元の開発リポジトリー（CheebowAudioKit、
Private）を使うので、保守者用。**配布しない**（署名・公証はしない。`SIGN_*`・`NOTARY_PROFILE` を断る）。

```sh
git status                      # FXfit の作業ツリーがコミット済みであること (スクリプトが確かめる)
FXFIT_LOCAL=1 scripts/package.sh
# 手元の JUCE・Rubber Band の写しを使うとき (固定の中身のハッシュと照合する):
#   FXFIT_LOCAL=1 JUCE_DIR=<JUCE 9.0.6 の写し> RUBBERBAND_DIR=<Rubber Band v4.0.0 の写し> scripts/package.sh
```

- 出力: `build/local/package/FXfit-<版>-local-macOS.pkg` と `BUILD-INFO.txt`（FXfit・Kit のコミット、依存、バイナリーのハッシュ）。
  `build/` は一時領域なので、残す pkg は別の場所へ移す（保守者は CheebowAudioKit の `artifacts/` に置く）。
- 共有ライブラリーは、手元の CheebowAudioKit（`KIT_DIR`、省略時は `../CheebowAudioKit`）のコミット済みの HEAD を書き出して使う
  （作業中の変更を入れない）。
- 識別子・構成・インストール先・パッケージの識別子は、上の配布用と同じ。About の画面の種別は Trial（`BUILD_KIND` で変えられる。
  配布用ビルドではないので Release とは名乗れない。D-014）。
