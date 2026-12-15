#!/bin/zsh
# The maintainer's entry point to the series tools (verification, PluginLab, release) that live in the private
# CheebowAudioKit development repository.
#
#   scripts/kit.sh where | doc | check <quick|standard|deep> [...] | release <step> [...] | isolated <out> <cmd...> | pluginlab-path
#
# The Kit is found at $CHEEBOW_KIT_DIR, or else next to this repository (../CheebowAudioKit). This script only
# finds it and hands the command over; the Kit's own tools do the work. No path of a particular machine is
# written here. Signing, notarization and publishing still need their explicit --approve-... options.
set -u
PRODUCT=FXfit
ROOT=${0:A:h:h}
KIT=${CHEEBOW_KIT_DIR:-$ROOT/../CheebowAudioKit}
ENTRY="$KIT/scripts/cheebow_product.sh"
if [ ! -x "$ENTRY" ]; then
    echo "kit.sh: the CheebowAudioKit development repository was not found (looked for $ENTRY)." >&2
    echo "  It is the maintainer's private tooling. Put it next to this repository or set CHEEBOW_KIT_DIR." >&2
    exit 3
fi
exec "$ENTRY" "$PRODUCT" "$ROOT" "$@"
