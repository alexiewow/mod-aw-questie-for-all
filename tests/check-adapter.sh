#!/bin/sh
# Simulate the core API; this is not an AzerothCore build.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$module/tests/stubs/AWQuestieTestCore.h.in" "$tmp/AWQuestieTestCore.h"
for header in Chat ChatCommand Config DBCStores ReputationMgr Group GossipDef Log ObjectAccessor ObjectMgr Player QuestDef ScriptMgr World WorldPacket WorldSession WorldSessionMgr QuestPackets CommandScript WorldScript PlayerScript; do
    printf '#include "AWQuestieTestCore.h"\n' > "$tmp/$header.h"
done
build_run() {
    "${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/adapter.cpp.in" -o "$tmp/test"
    "$tmp/test"
}
build_run
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -x c++ "$module/tests/metadata-cache.cpp.in" -o "$tmp/metadata-cache"
"$tmp/metadata-cache"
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
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/awqp-v3-adapter.cpp.in" -o "$tmp/awqp-v3-adapter"
"$tmp/awqp-v3-adapter"

# QFA.10 human management without Playerbots
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/management-adapter.cpp.in" -o "$tmp/management-standalone"
"$tmp/management-standalone"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/synch-adapter.cpp.in" -o "$tmp/synch-standalone"
"$tmp/synch-standalone"

# QFA.7 standalone path and optional Playerbots adapter.
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/abandon-adapter.cpp.in" -o "$tmp/abandon-standalone"
"$tmp/abandon-standalone"
sed 's/AWQuestieProbeCore.h/AWQuestieTestCore.h/' "$module/tests/stubs/AWQuestieShareTestPlayerbots.h.in" > "$tmp/AWQuestieShareTestPlayerbots.h"
for header in PlayerbotAI PlayerbotMgr; do printf '#include "AWQuestieShareTestPlayerbots.h"\n' > "$tmp/$header.h"; done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/abandon-adapter.cpp.in" -o "$tmp/abandon-playerbots"
"$tmp/abandon-playerbots"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/management-adapter.cpp.in" -o "$tmp/management-playerbots"
"$tmp/management-playerbots"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$tmp" -x c++ "$module/tests/synch-adapter.cpp.in" -o "$tmp/synch-playerbots"
"$tmp/synch-playerbots"
