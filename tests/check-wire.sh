#!/bin/sh
# Supply the root of an extracted, trusted Questie-335 addon.
set -eu
module=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
addon=$(CDPATH='' cd "${1:?Pass the extracted Questie-335 directory}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$module/src" -x c++ -o "$tmp/test" - <<'CPP'
#include "AWQuestieWire.h"
#include <iostream>
#include <cassert>
using namespace AWQuestie;
int main() {
    assert(Wire::Encode(Message::Snapshot,0,1,1,1).empty());
    assert(Wire::Encode(Message::Snapshot,1,1,9,8).empty());
    assert(Wire::Encode(Message::Update,1,0,1,1).empty());
    assert(Wire::Encode(Message::Update,1,1,1,0).empty());
    assert(Wire::Encode(Message::Remove,0).empty());
    assert(Wire::Encode(Message::Update,1,1,1,65536).empty());
    for(unsigned id : {7777,1,53,54,86,109,139,140,171,172,221,222,254,255,256,65529,65530,65535,65536,2147483646}) {
        unsigned mob = id==7777 ? 3333u : id;
        auto emit = [&](Message m,unsigned n) {
            auto s=Wire::Encode(m,id,mob,n,8);
            assert(s.starts_with("questie\t") && s.size()<=255);
            for (char c:s.substr(8))assert(c>=33 && c<=125);
            std::cout<<id<<' '<<mob<<' '<<n<<' '<<static_cast<unsigned>(m)<<' '<<s<<'\n';
        };
        emit(Message::Snapshot,3);
        emit(Message::Update,5);
        emit(Message::Update,8);
        emit(Message::Remove,0);
    }
}
CPP
"$tmp/test" > "$tmp/messages"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$module/src" -x c++ "$module/tests/sync.cpp.in" -o "$tmp/sync"
"$tmp/sync" > "$tmp/sync-messages"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$module/src" -x c++ "$module/tests/item-sync.cpp.in" -o "$tmp/item-sync"
"$tmp/item-sync" > "$tmp/item-sync-messages"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$module/src" -x c++ "$module/tests/multi-sync.cpp.in" -o "$tmp/multi-sync"
"$tmp/multi-sync" > "$tmp/multi-sync-messages"
cd "$addon"
"${LUA:-texlua}" "$module/tests/generate-layouts.lua" > "$tmp/multi-layouts.inc"
cmp "$module/src/AWQuestieMultiLayouts.inc" "$tmp/multi-layouts.inc"
printf 'QFA.2 pinned Questie objective layouts verified: %s\n' "$(grep -c '^    {' "$tmp/multi-layouts.inc")"
# Questie-335 changes how the stream stores bytes in its compatibility layer.
sed -n '/^local stringchar = string.char$/,/^local _QuestieNameplate = /p' Compat/Compat.lua |
    sed '/^local _QuestieNameplate = /d' > "$tmp/compat.lua"
"${LUA:-texlua}" "$module/tests/receive.lua" "$tmp"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$module/src" -x c++ "$module/tests/request.cpp.in" -o "$tmp/request"
"$tmp/request" "$tmp/requests"

"${LUA:-texlua}" "$module/tests/awqp-receive.lua" "$module"
