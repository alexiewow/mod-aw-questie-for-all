#!/bin/sh
# Simulates only the pinned core's probe API surface.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$module/tests/stubs/AWQuestieProbeCore.h.in" "$tmp/AWQuestieProbeCore.h"
for header in Chat Config Group Log ObjectAccessor Player PlayerScript ScriptMgr ServerScript World WorldPacket WorldScript WorldSession; do
    printf '#include "AWQuestieProbeCore.h"\n' > "$tmp/$header.h"
done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/probe.cpp.in" -o "$tmp/test"
"$tmp/test"
# QFA.6 native-offer and policy adapter, both standalone and with simulated Playerbots.
bash "$module/tests/check-share.sh"
