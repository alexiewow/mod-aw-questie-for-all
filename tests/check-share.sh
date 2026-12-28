#!/bin/sh
# Standalone and optional Playerbots simulated API builds.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$module/tests/stubs/AWQuestieProbeCore.h.in" "$tmp/AWQuestieProbeCore.h"
for header in Config Group Log ObjectAccessor ObjectMgr Player PlayerScript QuestPackets ScriptMgr ServerScript WorldPacket WorldScript WorldSession WorldSessionMgr; do
    printf '#include "AWQuestieProbeCore.h"\n' > "$tmp/$header.h"
done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/share-adapter.cpp.in" -o "$tmp/standalone"
"$tmp/standalone"
cp "$module/tests/stubs/AWQuestieShareTestPlayerbots.h.in" "$tmp/AWQuestieShareTestPlayerbots.h"
for h in PlayerbotAI PlayerbotMgr; do printf '#include "AWQuestieShareTestPlayerbots.h"\n' > "$tmp/$h.h"; done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/share-adapter.cpp.in" -o "$tmp/playerbots"
"$tmp/playerbots"
