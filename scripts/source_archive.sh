#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Makes one archive with the complete source of a release: FXfit at a commit, and the software it is built with at the
# commits pinned in that commit's CMakeLists.txt (CheebowAudioKit-Shared, JUCE, Rubber Band Library). The archive goes
# next to the installer of a release, so that the source of a distributed binary does not depend on other servers.
#
#   scripts/source_archive.sh [<commit or tag>] [<output folder>]
#
# Default: HEAD, build/source-archive. The dependencies are fetched from their public repositories (the URLs in
# CMakeLists.txt) as Git archives of the pinned commits. Environment (optional, for copies you already have; each must
# be a Git repository that contains the pinned commit):
#   SHARED_REPO, JUCE_REPO, RUBBERBAND_REPO   a URL or a local repository to fetch from instead
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REV="${1:-HEAD}"
OUT="${2:-$ROOT/build/source-archive}"
COMMIT="$(git -C "$ROOT" rev-parse --verify "$REV^{commit}")"

show() { git -C "$ROOT" show "$COMMIT:CMakeLists.txt"; }
VERSION="$(show | sed -nE 's/^project\(FXfit VERSION ([0-9.]+).*/\1/p')"
SHARED_COMMIT="$(show | sed -nE 's/^set\(FXFIT_KIT_SDK_COMMIT "([0-9a-f]{40})"\)/\1/p')"
JUCE_COMMIT="$(show | sed -nE 's/^set\(FXFIT_JUCE_COMMIT "([0-9a-f]{40})"\)/\1/p')"
RUBBERBAND_COMMIT="$(show | sed -nE 's/^ *COMMIT ([0-9a-f]{40})$/\1/p' | head -1)"
for value in "$VERSION" "$SHARED_COMMIT" "$JUCE_COMMIT" "$RUBBERBAND_COMMIT"; do
    [ -n "$value" ] || { echo "cannot read the version and the pinned commits from CMakeLists.txt of $COMMIT" >&2; exit 1; }
done

NAME="FXfit-$VERSION-source-with-dependencies"
WORK="$OUT/$NAME"
rm -rf "$WORK" "$OUT/$NAME.tar.gz"
mkdir -p "$WORK/FXfit" "$WORK/dependencies"

git -C "$ROOT" archive --format=tar "$COMMIT" | tar -x -C "$WORK/FXfit"

fetch() {   # <name> <repository> <commit>: the files of that commit, without the Git history
    local dir="$WORK/dependencies/$1" tmp
    tmp="$(mktemp -d)"
    git init -q "$tmp"
    git -C "$tmp" fetch -q --depth 1 "$2" "$3"
    [ "$(git -C "$tmp" rev-parse FETCH_HEAD)" = "$3" ] || { echo "$1: fetched another commit than $3" >&2; exit 1; }
    mkdir -p "$dir"
    git -C "$tmp" archive --format=tar "$3" | tar -x -C "$dir"
    rm -rf "$tmp"
}
fetch CheebowAudioKit-Shared "${SHARED_REPO:-https://github.com/cheebow/CheebowAudioKit-Shared.git}" "$SHARED_COMMIT"
fetch JUCE "${JUCE_REPO:-https://github.com/juce-framework/JUCE.git}" "$JUCE_COMMIT"
fetch rubberband "${RUBBERBAND_REPO:-https://github.com/breakfastquay/rubberband.git}" "$RUBBERBAND_COMMIT"

cat > "$WORK/README.txt" <<TXT
FXfit $VERSION - complete source

FXfit/                                 FXfit, commit $COMMIT
dependencies/CheebowAudioKit-Shared/   commit $SHARED_COMMIT  (https://github.com/cheebow/CheebowAudioKit-Shared)
dependencies/JUCE/                     commit $JUCE_COMMIT  (https://github.com/juce-framework/JUCE)
dependencies/rubberband/               commit $RUBBERBAND_COMMIT  (https://github.com/breakfastquay/rubberband)

Licences: FXfit/LICENSE (GNU AGPL v3.0 or later), FXfit/THIRD_PARTY_NOTICES.md, FXfit/LICENSES/, and the licence files
inside each dependency.

Build from these folders alone (macOS, Xcode, CMake 3.25 or later; nothing is downloaded):

  cmake -S FXfit -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \\
        -DCHEEBOW_COPY_PLUGIN=OFF -DCHEEBOW_DEV_IDENTITY=OFF \\
        "-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=\$PWD/dependencies/CheebowAudioKit-Shared" \\
        "-DFETCHCONTENT_SOURCE_DIR_JUCE=\$PWD/dependencies/JUCE" \\
        "-DFETCHCONTENT_SOURCE_DIR_RUBBERBAND=\$PWD/dependencies/rubberband"
  cmake --build build --parallel

The installer of the release was built by FXfit/scripts/package.sh from the same commits, fetched from the
repositories above (see FXfit/README.md).
TXT

# The same input gives the same archive: fixed order, owner and time (the time of the FXfit commit)
STAMP="$(git -C "$ROOT" show -s --format=%ct "$COMMIT")"
find "$WORK" -exec touch -h -t "$(date -r "$STAMP" +%Y%m%d%H%M.%S)" {} +
( cd "$OUT" && find "$NAME" -print | LC_ALL=C sort | tar --no-recursion --uid 0 --gid 0 --uname root --gname wheel -cf - -T - | gzip -n > "$NAME.tar.gz" )
rm -rf "$WORK"
echo "$OUT/$NAME.tar.gz"
shasum -a 256 "$OUT/$NAME.tar.gz"
