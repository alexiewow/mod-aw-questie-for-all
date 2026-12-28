#!/bin/sh
# Simulate the core API; this is not an AzerothCore build.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$module/tests/stubs/AWQuestieTestCore.h.in" "$tmp/AWQuestieTestCore.h"
cp "$module/tests/stubs/AWQuestieTestPlayerbots.h.in" "$tmp/AWQuestieTestPlayerbots.h"
for header in Chat ChatCommand Config Group Log ObjectAccessor ObjectMgr Player QuestDef ScriptMgr World WorldPacket WorldSession WorldSessionMgr CommandScript WorldScript; do
    printf '#include "AWQuestieTestCore.h"\n' > "$tmp/$header.h"
done
build_run() {
    "${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/adapter.cpp.in" -o "$tmp/test"
    "$tmp/test"
}
build_run
printf '#include "AWQuestieTestPlayerbots.h"\n' > "$tmp/PlayerbotMgr.h"
build_run
# Compile the protocol-neutral collector and compatibility projection against
# the same simulated core and Playerbots API.
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/collector.cpp.in" -o "$tmp/collector"
"$tmp/collector"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/multi-adapter.cpp.in" -o "$tmp/multi-adapter"
"$tmp/multi-adapter"
