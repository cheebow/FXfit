#!/usr/bin/env bash
# 配布用のインストーラー (.pkg) を作る: Universal (Apple Silicon + Intel) の VST3 / Audio Unit / Standalone アプリ。
#
#   scripts/package.sh
#
# 環境変数 (どれも省略できる):
#   SIGN_APP        "Developer ID Application: Name (TEAMID)"  プラグインとアプリに署名する
#   SIGN_PKG        "Developer ID Installer: Name (TEAMID)"    インストーラーに署名する
#   NOTARY_PROFILE  `xcrun notarytool store-credentials` で作ったキーチェーンのプロファイル名。
#                   指定すると Apple の公証に出し、通ったらチケットを付ける (SIGN_APP と SIGN_PKG が必要)
#   FXFIT_LOCAL     保守者用。1 にすると、署名なしの、自分の Mac で試すためのインストーラーを、固定した Shared でなく、手元の
#                   開発リポジトリー (CheebowAudioKit) の共有ライブラリーで作る (docs/DECISIONS.md D-008、docs/DEVELOPMENT.md §7)。
#                   配布しない。署名・公証はしない (SIGN_*・NOTARY_PROFILE を断る)。
#                   - 製品版の識別子 (FXfit、Fxft、info.cheebow.fxfit) で、配布用と同じ Universal の VST3 / AU / Standalone を作る。
#                     インストール先・パッケージの識別子も配布用と同じなので、正式版のインストーラーで上書きできる
#                   - 共有ライブラリーは、手元の CheebowAudioKit (KIT_DIR、省略時は ../CheebowAudioKit) のコミット済みの HEAD を
#                     書き出して使う (作業中の変更を入れない)。FXfit の作業ツリーも、コミット済みで変更がないこと
#                   - JUCE・Rubber Band は固定のコミットを取得する。手元の写しを使うなら JUCE_DIR・RUBBERBAND_DIR
#                     (どちらも固定の中身のハッシュと照合する: CHEEBOW_VERIFY_DEPENDENCY_CONTENT=ON)
#                   出力: build/local/package/FXfit-<version>-local-macOS.pkg と、ビルドの記録 BUILD-INFO.txt
#
# 何も指定しなければ、署名なしのインストーラーができる。この Mac で試すには十分だが、
# ほかの Mac では開けない (Gatekeeper が止める)。配布するものは、3 つとも指定して作る。
#
# 出力: build/dist/package/FXfit-<version>-macOS.pkg
#
# FXFIT_LOCAL を指定しなければ、CMakeLists.txt で固定した CheebowAudioKit-Shared から作る (配布用ビルド。手元の Kit を断る。
# 作業ツリーがコミット済みで、変更がないこと)。識別子は、シリーズの台帳に登録済み。
# リリースの工程 (保守者) は docs/DEVELOPMENT.md §6。シリーズのほかの製品 (POLYBRISK の scripts/package.sh) と同じ形式。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCAL="${FXFIT_LOCAL:-0}"
case "$LOCAL" in 0|1) ;; *) echo "FXFIT_LOCAL は 0 か 1 です: $LOCAL" >&2; exit 1;; esac
if [ "$LOCAL" = 1 ]; then
    BUILD="$ROOT/build/local"
else
    BUILD="$ROOT/build/dist"
fi
OUT="$BUILD/package"
ARTEFACTS="$BUILD/FXfit_artefacts/Release"

VERSION="$(sed -nE 's/^project\(FXfit VERSION ([0-9.]+).*/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$VERSION" ] || { echo "CMakeLists.txt からバージョンを読めません" >&2; exit 1; }

if [ -n "${NOTARY_PROFILE:-}" ] && { [ -z "${SIGN_APP:-}" ] || [ -z "${SIGN_PKG:-}" ]; }; then
    echo "公証 (NOTARY_PROFILE) には SIGN_APP と SIGN_PKG の両方が必要です" >&2
    exit 1
fi

# About の画面の種別: 配布用ビルドは Release (試用版は BUILD_KIND=Trial)。FXFIT_LOCAL=1 の版 (下) は Release と名乗れない
CONFIG_ARGS=(-DCHEEBOW_DISTRIBUTION_BUILD=ON "-DCHEEBOW_BUILD_KIND=${BUILD_KIND:-Release}")
if [ "$LOCAL" = 1 ]; then
    if [ -n "${SIGN_APP:-}${SIGN_PKG:-}${NOTARY_PROFILE:-}" ]; then
        echo "手元で使うインストーラー (FXFIT_LOCAL=1) は署名・公証しません。SIGN_APP・SIGN_PKG・NOTARY_PROFILE を外してください" >&2
        exit 1
    fi
    if [ -n "$(git -C "$ROOT" status --porcelain --untracked-files=all)" ]; then
        echo "FXfit の作業ツリーに、コミットしていない変更があります (記録できるビルドにするため、先にコミットする)" >&2
        exit 1
    fi
    KIT="$(cd "${KIT_DIR:-$ROOT/../CheebowAudioKit}" && pwd)"
    KIT_COMMIT="$(git -C "$KIT" rev-parse HEAD)"
    FXFIT_COMMIT="$(git -C "$ROOT" rev-parse HEAD)"
    KIT_SRC="$BUILD/kit-$KIT_COMMIT"
    if [ ! -f "$KIT_SRC/cmake/CheebowPlugin.cmake" ]; then
        rm -rf "$KIT_SRC"
        mkdir -p "$KIT_SRC"
        git -C "$KIT" archive --format=tar "$KIT_COMMIT" | tar -x -C "$KIT_SRC"
    fi
    CONFIG_ARGS=(-DCHEEBOW_DISTRIBUTION_BUILD=OFF
                 -DCHEEBOW_VERIFY_DEPENDENCY_CONTENT=ON
                 "-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=$KIT_SRC"
                 "-DCHEEBOW_BUILD_KIND=${BUILD_KIND:-Trial}")   # 手元で使う版: Trial (About に出る。ヘッダーに印は出さない)
    [ -n "${JUCE_DIR:-}" ] && CONFIG_ARGS+=("-DFETCHCONTENT_SOURCE_DIR_JUCE=$JUCE_DIR")
    [ -n "${RUBBERBAND_DIR:-}" ] && CONFIG_ARGS+=("-DFETCHCONTENT_SOURCE_DIR_RUBBERBAND=$RUBBERBAND_DIR")
fi

echo "== Building version $VERSION (arm64 + x86_64)$([ "$LOCAL" = 1 ] && echo ', local use')"
mkdir -p "$BUILD"
rm -rf "$ARTEFACTS"        # 前の名前やバージョンの成果物を残さない
cmake -S "$ROOT" -B "$BUILD" \
      -DCMAKE_BUILD_TYPE=Release \
      "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" \
      "${CONFIG_ARGS[@]}" \
      -DCHEEBOW_DEV_IDENTITY=OFF \
      -DCHEEBOW_COPY_PLUGIN=OFF \
      -DCHEEBOW_FORBID_PLUGIN_COPY=ON \
      -DFXFIT_BUILD_TESTS=OFF > "$BUILD/configure.log" 2>&1 || { tail -30 "$BUILD/configure.log"; exit 1; }
grep -q '^CHEEBOW_COPY_PLUGIN:BOOL=OFF$' "$BUILD/CMakeCache.txt" || { echo "CHEEBOW_COPY_PLUGIN が OFF ではありません" >&2; exit 1; }
cmake --build "$BUILD" --target FXfit_VST3 FXfit_AU FXfit_Standalone \
      --parallel "$(sysctl -n hw.ncpu)" > "$BUILD/build.log" 2>&1 || { grep -E "error" "$BUILD/build.log" | head -30; exit 1; }

VST3="$(ls -d "$ARTEFACTS"/VST3/*.vst3 | head -1)"
AU="$(ls -d "$ARTEFACTS"/AU/*.component | head -1)"
APP="$(ls -d "$ARTEFACTS"/Standalone/*.app | head -1)"
NAME="$(basename "$VST3" .vst3)"
[ "$NAME" = "FXfit" ] || { echo "製品版の名前ではありません: $NAME (CHEEBOW_DEV_IDENTITY=OFF でビルドされていない)" >&2; exit 1; }
BUNDLE_ID="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Contents/Info.plist")"

for bundle in "$VST3" "$AU" "$APP"; do
    binary="$bundle/Contents/MacOS/$NAME"
    archs="$(lipo -archs "$binary")"
    case "$archs" in *arm64*x86_64*|*x86_64*arm64*) ;; *) echo "$bundle が Universal ではありません: $archs" >&2; exit 1;; esac
done

# ---- 署名 ------------------------------------------------------------------
if [ -n "${SIGN_APP:-}" ]; then
    echo "== Signing with: $SIGN_APP"
    for bundle in "$VST3" "$AU" "$APP"; do
        codesign --force --timestamp --options runtime --sign "$SIGN_APP" "$bundle"
    done
    codesign --verify --strict "$VST3" "$AU" "$APP"
else
    echo "== SIGN_APP が未設定: プラグインはビルド時の (ad hoc の) 署名のまま"
fi

# ---- 部品ごとのパッケージ ----------------------------------------------------
rm -rf "$OUT"
mkdir -p "$OUT/parts" "$OUT/resources"

component() {   # <bundle> <install location> <id suffix>
    local stage="$OUT/stage-$3"
    mkdir -p "$stage"
    ditto "$1" "$stage/$(basename "$1")"

    # 必ず指定のフォルダーへ入れる (別の場所にあるコピーへ上書きしない)
    local plist="$OUT/parts/$3.plist"
    pkgbuild --analyze --root "$stage" "$plist" > /dev/null
    if /usr/libexec/PlistBuddy -c "Print :0:BundleIsRelocatable" "$plist" > /dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :0:BundleIsRelocatable false" "$plist"
    fi

    pkgbuild --root "$stage" --component-plist "$plist" \
             --install-location "$2" \
             --identifier "$BUNDLE_ID.pkg.$3" --version "$VERSION" \
             "$OUT/parts/$3.pkg" > /dev/null
    rm -rf "$stage"
}

component "$VST3" "/Library/Audio/Plug-Ins/VST3"       vst3
component "$AU"   "/Library/Audio/Plug-Ins/Components" au
component "$APP"  "/Applications"                      app

# ---- インストーラー -----------------------------------------------------------
{
    cat "$ROOT/LICENSE"
    printf '\n\n==========================================================================\n\n'
    cat "$ROOT/THIRD_PARTY_NOTICES.md"
    # ライセンスの全文 (GPL v3 と、プラグインに入る第三者のコードのもの): インストーラーの画面で読める
    for text in "$ROOT/LICENSES/GPL-3.0.txt" "$ROOT"/LICENSES/third-party/*.txt; do
        printf '\n\n==========================================================================\n%s\n==========================================================================\n\n' "${text#"$ROOT"/}"
        cat "$text"
    done
} > "$OUT/resources/LICENSE.txt"

cat > "$OUT/distribution.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>$NAME $VERSION$([ "$LOCAL" = 1 ] && echo ' (local build)')</title>
    <license file="LICENSE.txt"/>
    <options customize="always" require-scripts="false" hostArchitectures="arm64,x86_64"/>
    <os-version min="12.0"/>
    <choices-outline>
        <line choice="vst3"/>
        <line choice="au"/>
        <line choice="app"/>
    </choices-outline>
    <choice id="vst3" title="VST3 plugin" description="For Cubase, Studio One, REAPER and other VST3 hosts.">
        <pkg-ref id="$BUNDLE_ID.pkg.vst3"/>
    </choice>
    <choice id="au" title="Audio Unit plugin" description="For Logic Pro, GarageBand and other Audio Unit hosts.">
        <pkg-ref id="$BUNDLE_ID.pkg.au"/>
    </choice>
    <choice id="app" title="Standalone app" description="Runs without a host, in the Applications folder.">
        <pkg-ref id="$BUNDLE_ID.pkg.app"/>
    </choice>
    <pkg-ref id="$BUNDLE_ID.pkg.vst3" version="$VERSION">vst3.pkg</pkg-ref>
    <pkg-ref id="$BUNDLE_ID.pkg.au" version="$VERSION">au.pkg</pkg-ref>
    <pkg-ref id="$BUNDLE_ID.pkg.app" version="$VERSION">app.pkg</pkg-ref>
</installer-gui-script>
XML

if [ "$LOCAL" = 1 ]; then
    PKG="$OUT/$NAME-$VERSION-local-macOS.pkg"
else
    PKG="$OUT/$NAME-$VERSION-macOS.pkg"
fi
SIGN_ARGS=()
[ -n "${SIGN_PKG:-}" ] && SIGN_ARGS=(--sign "$SIGN_PKG" --timestamp)

productbuild --distribution "$OUT/distribution.xml" --package-path "$OUT/parts" \
             --resources "$OUT/resources" ${SIGN_ARGS[@]+"${SIGN_ARGS[@]}"} "$PKG" > /dev/null

[ -n "${SIGN_PKG:-}" ] || echo "== SIGN_PKG が未設定: インストーラーは署名なし"

# ---- 公証 ------------------------------------------------------------------
if [ -n "${NOTARY_PROFILE:-}" ]; then
    echo "== Sending to Apple for notarisation (数分かかります)"
    xcrun notarytool submit "$PKG" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$PKG"
    spctl --assess --type install -vv "$PKG"
fi

if [ "$LOCAL" = 1 ]; then
    {
        echo "FXfit $VERSION local build (not for distribution; unsigned, not notarised)"
        echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "FXfit commit: $FXFIT_COMMIT"
        echo "CheebowAudioKit commit (exported, no local changes): $KIT_COMMIT"
        echo "JUCE: $(sed -nE 's/^set\(FXFIT_JUCE_COMMIT "([0-9a-f]+)"\)/\1/p' "$ROOT/CMakeLists.txt") (content checked)"
        echo "Rubber Band: $(sed -nE 's/^ *COMMIT ([0-9a-f]{40})$/\1/p' "$ROOT/CMakeLists.txt" | head -1) (content checked)"
        echo "identity: $NAME, $BUNDLE_ID"
        for bundle in "$VST3" "$AU" "$APP"; do
            echo "$(basename "$bundle"): $(lipo -archs "$bundle/Contents/MacOS/$NAME"), sha256 $(shasum -a 256 "$bundle/Contents/MacOS/$NAME" | cut -d' ' -f1)"
        done
        echo "pkg sha256: $(shasum -a 256 "$PKG" | cut -d' ' -f1)"
    } > "$OUT/BUILD-INFO.txt"
fi

echo "== Done: $PKG"
