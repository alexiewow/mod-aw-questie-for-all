#!/bin/sh
# Simulate the core API; this is not an AzerothCore build.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$module/tests/stubs/AWQuestieTestCore.h.in" "$tmp/AWQuestieTestCore.h"
for header in Chat ChatCommand Config DBCStores ReputationMgr Group Log ObjectAccessor ObjectMgr Player QuestDef ScriptMgr World WorldPacket WorldSession WorldSessionMgr CommandScript WorldScript PlayerScript; do
    printf '#include "AWQuestieTestCore.h"\n' > "$tmp/$header.h"
done
build_run() {
    "${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/adapter.cpp.in" -o "$tmp/test"
    "$tmp/test"
}
build_run
# Compile all projections against the simulated standalone core.
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/collector.cpp.in" -o "$tmp/collector"
"$tmp/collector"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/multi-adapter.cpp.in" -o "$tmp/multi-adapter"
"$tmp/multi-adapter"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/party-adapter.cpp.in" -o "$tmp/party-adapter"
"$tmp/party-adapter"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/native-state.cpp.in" -o "$tmp/native-state"
"$tmp/native-state"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/awqp-adapter.cpp.in" -o "$tmp/awqp-adapter"
"$tmp/awqp-adapter"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/awqp-v2-adapter.cpp.in" -o "$tmp/awqp-v2-adapter"
"$tmp/awqp-v2-adapter"
