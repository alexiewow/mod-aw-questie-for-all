# AlexieWoW — Deep Questie Integration
## Source investigation, proposed technical specification and development gates

28 December 2026 • target release 2027-03

**Status:** DI.1–DI.4 investigated against the actual Questie 9.6.0-335 archive; selected findings verified by executing the addon code with simulated client APIs. DI.5–DI.6 partially verified against archived server files. DI.7–DI.8 are proposals for review, not accepted implementation decisions. No production code, Git repositories or server configurations have been modified by this investigation.

### 1. Design baseline

- `mod-aw-questie-for-all` provides authoritative information for human and bot party members. Standard Questie and AlexieWoW Quest Protocol (AWQP) are projections of one collected state; most applicable state changes are sent through both. Standard Questie users need no AW client addon.
- `aw-questielog`, displayed as QuestieLog, is the standalone 3.3.5a party quest log replacement. Questie is optional, with graceful reduction of optional integration. Server/AWQP data takes priority over Questie data. Personal progress is calculated exactly as Questie calculates it; party progress is the arithmetic mean of the same individual values for current holders, including the local player when applicable.
- Normal quest categories, distinct party-only entries, expandable member/objective rows, and personal/party percentages. Retain a quest after the viewer hands it in while another member still holds it.
- Automatic acceptance of eligible shared quests by bots is configurable and defaults enabled. Remote abandonment policy values are `no|controlled|all`, default `controlled`. Human characters (including a human running selfbot automation) are never remotely abandoned.
- No AzerothCore or mod-Playerbots patches. Questie modifications are optional if unavoidable, with a graceful fallback for other versions.
- Preserve production-aligned source revisions through development. Update upstream approximately one month before the quarterly release, before acceptance testing.

### 2. Evidence and scope

Reference inputs:

| Source | Scope |
|---|---|
| Questie-335.zip | TOC confirms 3.3.5a interface 30300, addon 9.6.0-335; communications 5.0 |
| aw-questie-qp3-dependencies.tar.gz | Select AzerothCore and Playerbots headers/implementations; not complete pinned checkouts |
| QP.4 v1.0 reconstructed workspace | Pre-rename module implementation and tests; user's rename and live regression accepted, but the latest committed renamed source has not been independently read |
| Sentinel operator reports | Source selection: AzerothCore 03fe7958, Playerbots b7425db6; module rename committed; Coldforge acceptance reported |

SHA-256 of retained reference ZIP: `72823cb321472c81e6951fd01f64c7641578c355f3c6355d86a578bcc80378da`.
Server dependency archive: `ca792d1c710432ac388d659deee80f4de8cc2d2f9ba560f0fe9b1f0037b546e9`.
The archived server files do not carry a verified commit manifest; revalidate against the pinned checkout before implementing server changes.

## DI.1 — Standard Questie communication

Source: `Modules/Network/QuestieComms.lua` (QComms); `Modules/Libs/QuestieSerializer.lua:307–334`; `Modules/QuestieStream.lua`; `Compat/Compat.lua` stream compatibility code.

Prefix `questie`, payload serialized with b89. The serializer wraps a table under outer key 1. Normal message envelope uses `ver` (addon version string, e.g. 9.6.0), `msgVer` (5.0), `msgId`. Major protocol version must match; addon version comparison may trigger upgrade notifications. Actual transport sender overrides any payload playerName; own-sender packets ignored by Questie. WHISPER and PARTY are already used by the bridge. Questie's AceComm/ChatThrottleLib supports longer fragmented sends; our existing server encoder only emits a single-part prefix+tab+payload no longer than 255 bytes, which is a conservative existing limit, not a newly proven universal client wire limit.

| ID | Semantics / payload | Recommended coverage |
|---:|---|---|
| 1 | `quest={id,objectives}`; objectives indexed by 1-based client objective index, each `{id,typ,fin,ful,req}` | Generalize existing encoder. Entire quest objective array, not a single objective delta. |
| 2 | `id=questId`; remove quest for transport sender | Retain; explicit removal is essential. |
| 10 | `rawQuestList` keyed by quest ID, values in message 1 quest format | Legacy full-log form; implement if required for equivalent behavior or compatibility. |
| 11 | Full-log request (envelope only) | Receive, validate requester membership/session, respond directly. Reference 9.6 selects 12 when requesting addon major >5; otherwise 10. |
| 12 | `[1]=[questCount, questId, objectiveCount, entityId, ASCII type, fulfilled, required, ...]` repeated per quest. Dense ordered objectives. | Generalize existing compact snapshots; group multiple whole quests when fitting; do not split a quest into partial arrays. |
| 13 | Nearby YELL progress, class-bearing compact encoding; not party-only | Explicitly exclude from ordinary party synchronization. Do not broadcast party quest state outside the party. |
| 14 | Compact update: `[1]=[questId, objectiveCount, entityId, ASCII type, fulfilled, required, ...]` | Receiver implemented; normal sending path uses 1 (14 marked future use). Candidate fallback for larger whole-quest updates after live tests. |

IDs 3–9 in a commented historical NYI block are not implemented; the commented alternative ID 2 has no bearing on real removal packet. No separate standard packet for explicit accepted/failed/rewarded lifecycle or abandonment command. Empty objective lists can be received as cache entries (verified with IDs 1 and 12), but native full-log builder only serializes compact entries when it finds regular objectives; benefit and compatibility for zero-objective quests require live verification. Message 10/12 “full log” means a set of additive quest updates. It is not a transaction and omission does not delete old entries. Reference builder splits blocks at about 200 serialized data bytes before envelope and schedules whisper blocks at short intervals. The standard protocol has no snapshot begin/end or sequence IDs.

**Transport recommendation:** retain the known recipient-specific GUID-based `ChatHandler::BuildChatPacket` path for targeted server sends. Keep explicit remove on disappearance and periodic bounded recovery snapshots, request-driven resync on message 11, and no synthetic progress during automatic operation. If a whole quest cannot fit in an ID 1 packet use a tested compact representation (14 or 12); if compact still exceeds safe bound, withhold standard projection and report reason until safe fragmentation is verified. Never send different fragments as independent partial quest updates. Do not assume Questie's own full-list block builder is bug-free for objective-less rows.

**Sources:** QComms:64–88 (types), 275–326 (updates/removal), 344–508 (compact formats), 624–782 (full log and requests), 786–978 (encode/decode/dispatch), 981–1108 (transport). Existing QP.4 `AWQuestieWire.h`, `AWQuestieSync.h`, `QuestiePlayerbots.cpp:254–268`.

## DI.2 — Personal and party completion

Verified `Modules/Tracker/TrackerUtils.lua:714–742` and `Modules/Tracker/QuestieTracker.lua:840–843`:

If quest:IsComplete() == 1 **or** the normal Questie Objectives table is empty, fractional completion = 1. Otherwise fraction = sum(Collected / Needed) / objective count. Display = floor(fraction × 100), not rounding to nearest. No explicit clamp in this formula. The percentage excludes the separate SpecialObjectives table. Questie obtains completion from its cache, may infer completion when real objectives are all finished, and normalizes objective counts to required on reported completion (`QuestLogCache.lua:158–168, 211–220`). Its 3.3.5a adapter removes “log” leaderboard entries, parses progress text, defaults uncounted objectives to 0/1 or 1/1, and sometimes uses a cached progress value to compensate for lagging client data (`Compat/Compat.lua:2439–2483`).

**Critical distinction:** authoritative readiness is not defined by percentage. A quest with no regular objectives can show 100% before an event occurs, and even a failed empty-objective quest displays 100%. Require separate lifecycle/ready indicator. Unknown, unavailable or zero-required invalid fraction is not established zero or an empty regular objective set; show unavailable rather than emit NaN. A discrepancy for malformed or custom quest data must be documented, not disguised as exact parity.

Proposed AW model: compute using normalized, **Questie-equivalent** ordinary objectives, not all native conditions. Keep full fractional precision, use floor for personal/member display, and calculate mean over unrounded fractions of known current holders; if any holder's progress is unknown, show party result as unknown/partial explicitly rather than silently dropping a holder. Proposed party display floor for consistency (confirm). Example 5/8 -> 62%, 2/3 -> 66%; 10/20 plus 0/1 -> 25%; two objectives 12/15 and 6/15 -> 60%.

The exact server-to-Questie mapping is still required; the percentage arithmetic is settled. Client API lag and database/version differences make instantaneous exact equality with every unmodified Questie client impossible to promise. Acceptance compares stable states against the reference version; use an agreed mapping and gracefully indicate non-comparability for unsupported data.

## DI.3 — Objective identity and ordering

Questie's `Database/QuestieDB.lua:3257–3378` builds ObjectiveData in creature, object, item, reputation, kill-credit, spell order, then event. It applies explicit `itemObjectiveFirst` and `killCreditObjectiveFirst` corrections. Examples: quest 503 and 5088, multiple WotLK kill-credit exceptions including 11652. `Modules/Quest/QuestieQuest.lua:1579–1630` joins that list to localized client leaderboard rows by index and populates Objectives; SpecialObjectives are separate. `MapIconTooltip.lua:662–690` retrieves remote data using the map icon's ObjectiveIndex. Correct entity ID alone is therefore insufficient.

AzerothCore `QuestDef.h:35–36, 300–306, 408–422` has 4 NPC/GO count slots (signed target IDs, positive creature, negative object), 6 item slots, and status stores separate creature/GO, item, player and event counters. These are not automatically identical to one-based Questie objective indices.

Recommended source/projection mapping:

| Native requirement | Authoritative value | Standard Questie projection |
|---|---|---|
| NPC kills, talk or cast credit | stored CreatureOrGOCount / verified quest-slot counter; native source slot | `m` for verified creature objective mapping; no fabricated spell ID |
| GO interactions | stored CreatureOrGOCount; absolute ID of negative target | `o` for verified gameobject map |
| Item | stored ItemCount (not bag inventory estimate) | `i`, Questie registers sources itself |
| Exploration/event | Explored flag, independently of other counters | type `e` only if actual compatible index and representation proven. Event normally has no entity ID, so no entity tooltip; compact packets need numeric ID, cannot assume arbitrary dummy ID is valid. |
| Player kills | PlayerCount, GetPlayersSlain | verify client representation; do not masquerade as creature |
| Reputation | faction requirement, actual reputation, core readiness | verify client normalization and ID conventions; no ordinary creature/item/object tooltip |
| Money | required money and actual sufficient funds, where required | lifecycle/extra condition in AWQP; parity projection only if client uses regular objective |
| Timed quest | timer, failed status | status/timer metadata; not invented countable objective |
| No regular objective | explicit empty array + actual lifecycle state | empty entry where supported; do not assume complete from emptiness |

Maintain stable AW native objective keys (kind + native source slot/faction/condition identity), typed data, and independent optional Questie index, rather than using Questie display indexes as database positions. Complete normalized projection requires a validated mapping; no guessing on mixed NPC/GO, corrected ordering, event, extra objectives and custom quests. Conservative standard projection omits whole unsupported quests rather than advertising misleading partial arrays. AWQP can still carry native truthful state, while comparable percentage remains unknown if the mapping is incomplete.

Approach proposal: derive deterministic simple objectives directly from core slots; generate/validate exceptional mapping against the exact reference Questie database and correction logic offline as necessary. Decide later whether a small pinned compatibility mapping is needed (avoid importing Questie's entire database into the module). A user-supplied read-only GM diagnostic and client-side dump of ordered raw leaderboard/Questie objectives will help compare actual quests. Evaluate licensing and updates before distributing any derived compatibility data.

## DI.4 — Remote cache and conflicts

Verified actual Lua callback/serializer against simulated WoW APIs:
- IDs 1, 10, 12, 14 handle multi-objective arrays, same-creature multiple quests and sender separation.
- Identical duplicate updates are idempotent for ordinary stable objective keys.
- Later arrival overwrites previous complete array regardless of age; stale packets can regress a count or resurrect a removed quest. Legitimate item loss can decrease progress, so “take the maximum” is invalid.
- If object set/type changes, old tooltip registrations survive an update missing a prior objective. Explicit ID 2 cleans old keys. Existing reconciler removes before changing type or target; retain this for arbitrary vectors, comparing index/type/entity identity, not just count.
- Full list 10/12 merges without pruning omissions. An empty quest entry is representable, but visibility is limited to UI surfaces with relevant tooltips.
- Own sender packet ignored; payload playerName overwritten by transport sender. Standard Questie cannot tell whether a packet with a character's GUID came from that character's addon or the module.
- Local quest removal sends ID 2 for local player; remote cached state is keyed by quest and remote player, not contingent on viewer holding the quest. Source: `QuestEventHandler.lua:314–328`, QComms:819–890. Individual party tooltip eligibility is checked using party membership (`Tooltips/Tooltip.lua:334–395, 546–585`); group leave resets all remote tables (`QuestieEventHandler.lua:581–585`). Remote quest-only data can appear on entity tooltips. Map tooltip progress is rendered for existing icons; this is **not** proof that standard Questie creates map markers or tracker entries for party-only quests. That is a separate optional integration goal.

**Conflict policy proposal:** AWQP consumes only authenticated server-source state. With unmodified Questie, exact same-value packets are harmless, but conflicting data remains last arrival wins; recovery snapshots mitigate stale data, not guarantee exclusive authority. For human sources evaluate server-side filtering of redundant standard party messages via existing player/chat hooks, but only after confirming LANG_ADDON/group routing and compatibility (do not suppress YELL, unrelated add-ons, version handshakes or unsupported formats). If not reliably possible, retain unmodified clients and make limitation explicit; a small optional Questie fork can prioritize authoritative messages if distinguishing source is proven. Do not globally suppress Questie messages or modify upstream core/Playerbots.

## DI.5 — Core state and hooks

Verified on archived source:
- `World.cpp:1255,1356` map update precedes OnWorldUpdate; retain proven world-thread polling after map updates. `WorldSessionMgr::GetAllSessions`, `Group::GetMemberSlots`, `ObjectAccessor::FindPlayer`, `WorldSession::IsHeadless` support enumeration/selection. Start with ordinary parties; raid/BG/BF excluded by prior implementation. Whether to include raids later needs explicit scope and load testing. Solo players can use AWQP own-log data and local metadata; no standard party packets when ungrouped.
- Collect once per online ready character in eligible party per poll (deduplicate per group), fan out per recipient. Use GUID + quest ID, per-acceptance instance/revision and recipient epoch, no game pointers persisted across ticks. Cache authoritative state separate from protocol publication caches. Non-playerbots builds still collect humans, Playerbots management unavailable. Include ready headless party sources for read-only generalization even when not controlled, subject to real party membership; check config/scope for random bot inclusion. Disconnected roster entries become unavailable, not retroactively rewarded; exclude their unknown progress only if no longer current party/quest holder (do not label unknown as zero).
- `Player.h:1448–1554,1641–1648`, `PlayerQuest.cpp:520–588,611–672,1865–1888` active slots/status, counters, Explored, timer. Read by const map lookup, not operator[]; readiness comes from core quest status, not computed percentage. Confirm reputation/money, timed and scripted conditions without side-effectful eligibility calls during read polling. Metadata accessors include title, zone or sort, details, objectives, rewards, level; localize with appropriate core APIs after inspecting exact source. Avoid per-tick SQL.
- `PlayerScript.h:264,487,778,786` provides OnPlayerCompleteQuest, OnPlayerBeforeQuestComplete, OnPlayerQuestAbandon and OnPlayerQuestAccept. Important: OnPlayerCompleteQuest called at end of **RewardQuest** (PlayerQuest.cpp:903), not merely when ready. Hook names alone misleading. GroupScript has OnAddMember/RemoveMember/Disband; player login/logout hooks available. Use these for dirty notifications/lifecycle transitions if verified and thread-safe (queue immutable IDs only); periodic reconciliation as correctness fallback. Do not intercept or change core behavior on pre-completion hook.
- Repeatable quests need acceptance-instance identity and removal cause from lifecycle hooks, because rewarded history does not imply current-instance reward. Active slot precedence; post-reward observation plus event for same-tick remove/reaccept. Avoid historical quest broadcasting; for party-only viewer-status request, lookup only relevant quest IDs. Preserve rewarded vs never held for alerting, with “unknown” where repeatable history cannot be assigned to instance.
- `PlayerScript.h:342,693–745` chat hooks, including group overload and mutable message. The actual chat handler is missing from archive, so incoming addon message interception, prefix consumption, client impersonation resistance and thread scheduling are explicit gates. `Chat.cpp:273–379` packet construction accepts GUIDs; current bridge sends targeted SMSG_MESSAGECHAT. Verify 3.3.5a sender handling in-game.

## DI.6 — Sharing, abandonment and control

**Sharing:** `Player::CanShareQuest` checks shareability, active status row and pool availability (PlayerQuest.cpp:1532–1550). `CanTakeQuest` checks full eligibility (252–264); `CanAddQuest` checks log space and source item capacity (266–289). `AddQuestAndCheckCompletion` invokes normal acceptance hook and auto-completion (423–429). `AddQuest` initializes counters, source items, timers (including inheritance from sharing player), flags, persistence and side effects. Do NOT infer shared quest intent merely because owner accepts a quest or both have matching quest IDs. Need actual share handler or Playerbots invitation packet path; avoid duplicate acceptance, validate live pending offer and same party, use standard accept pathway, log/return precise per-target result. If no interception hook exists without patching, investigate existing Playerbots behavior or narrowly implement while observing a real pending offer through public APIs; alternate AW addon explicit share flow cannot replace standard native share requirement without user approval.

**Abandonment:** PlayerQuest.cpp:971–986 confirms `Player::AbandonQuest` only destroys quest-bonded items; it does not clear quest log or status by itself. `RemoveActiveQuest` (1569–1584) clears status map/save marker but not all native abandonment side effects. The existing `WorldSession::HandleQuestLogRemoveQuest` declaration is in WorldSession.h:980. Inspect implementation/packet construction before choosing safe reuse; prefer executing the normal bot-session operation through supported core/Playerbots API. Do not bypass restrictions or synthesize DB writes. Verify inventory/source/equipped items, timer cleanup, quest flags, achievements/hooks and persistence. Failed operations stay in log.

**Control:** existing module uses ready headless session plus owner manager membership via `sPlayerbotsMgr.GetPlayerbotMgr(requester)->GetPlayerBot(targetGUID)==target`; `PlayerbotMgr.h:43–46,91,122–123` and implementations 493–499,1863–1897 support it. This is stronger than same account or a mutable AI master pointer. Inspect PlayerbotAI/action and holder paths before accepting other explicitly controlled random-bot cases. For `no` reject all; `controlled` require authoritative control check; `all` permit any genuine eligible headless party bot; never non-bot/human or out-of-party. Confirm target identity/quest instance at execution, not merely on receipt. Fail closed without Playerbots API; do not classify class by username/account prefix. `all` broadens permissions only if operator explicitly configures it. Return denial per target, no hidden successes.

Missing source dependencies: actual QuestHandler/ChatHandler implementations, opcode packet definitions, script dispatch and Playerbots packet/action/quest control paths; need exact current module and pinned core/Playerbots sources before finalizing operations. No claim that native automatic acceptance/abandonment is already supported or that interception can be implemented without patches.

## DI.7 — AlexieWoW Quest Protocol (proposed v1 functional contract)

Do not use the Questie b89 format for AWQP. Separate prefix (candidate `AWQ`), compact deterministic versioned encoding independent of Questie; ASCII-safe framing and escaping, no embedded NUL, bounded messages and input lengths. Exact prefix, field codes, encoding, byte/chunk limit and golden byte vectors to be frozen after transport spike. Server source is authoritative; do not trust player-supplied identity or advertised ownership. Candidate for server-origin discriminator: targeted addon WHISPER stamped with recipient's own GUID and client accepts server-state messages only from its own transport name, coupled with server ingress consumption of reserved prefix and message direction. Verify native client self-sender event, routing and anti-spoofing; prefix alone is not authentication. If other players can spoof accepted server identity, block implementation until secure transport is proven. Local UI forgery by the local user is not server authority.

### Logical data contract

- Envelope: major/minor protocol version; message type; server stream/session epoch; monotonic sequence for authoritative messages; request ID for operations; bounded length/fragments. Use string/byte-safe GUID representation (Lua numbers cannot exactly represent arbitrary 64-bit GUIDs).
- Scope: current recipient, roster epoch and subject GUID; identity (name/class, human/headless/unknown), availability and per-target allowed management capabilities. Membership validated continuously; no party data exposure to unrelated sessions.
- Quest instance: subject/quest ID/instance token, active lifecycle status (in-progress, ready, failed), current objective vector, normalized completion fraction or unavailable, and revision. Removals use explicit reason (rewarded, abandoned, membership lost, unavailable, other/unknown); retain local viewer completion history only for relevant live party quests. No unbounded historical logs.
- Objective: native key, typed entity ID when applicable, optional Questie index, fulfilled/required when meaningful, completion state, known/unknown, localized display metadata separate from changing counts. Distinguish zero, absent and unknown; no invented counters.
- Quest metadata: ID, category/zone, title, level/type, localized description/reward/objective labels, only fields needed by log; cached per locale/quest/template version; send on demand rather than every state delta. Need verify core metadata/locale APIs and limits. No dependence on Questie DB for essential interface.
- Server result: request ID, quest ID and per-target success/error code (policy-denied, not controlled, not party, not held, stale instance, not eligible, log full, inventory full, source operation failed, etc.). Success after core state confirmed. Error codes provisional.

### Message families (names are logical, not numeric wire IDs)

| Direction | Message | Purpose |
|---|---|---|
| client -> server | HELLO | Negotiate version/capabilities, declare readiness; initial snapshot |
| server -> client | WELCOME | Accepted version, server capabilities/policy, epoch |
| client -> server | RESYNC | Request current consistent snapshot, rate-limited |
| server -> client | SNAP_BEGIN / SNAP_CHUNK / SNAP_END | Full logical state, roster, self and remote holdings; bounded chunks, transaction ID, sequence range/expected count |
| server -> client | ROSTER | Membership availability and control/capabilities changes |
| server -> client | QUEST_UPSERT | Entire changed quest instance and objectives; revision |
| server -> client | QUEST_REMOVE | Exact instance/reason and revision, not whole quest globally |
| client -> server | META_REQUEST | Request authorized currently held/relevant quest metadata |
| server -> client | META_RESPONSE | Cached metadata with version/locale + bounded fragmentation |
| client -> server | ABANDON_REQUEST | Request ID, quest ID, target GUID(s) / eligible-bots selector, expected instance token(s) |
| server -> client | OP_RESULT | Per-target authoritative outcome, actual state reconciled |
| server -> client | DISABLED / ERROR | Protocol/configuration/validation issue (rate-limited) |

Full snapshot must atomically replace previous recipient view only after all chunks received for same epoch; queue/apply later deltas in order, reject stale epochs/sequences, detect gaps, timeout and resync. Bound assembly memory, max fragments and rate; no unbounded retry. Reuse bounded pending operation queues with deduplication; execute mutations after validation on appropriate server thread. No client-issued commands for arbitrary players, data paths or database updates. If HELLO not sent, no AWQP stream needed; standard compatibility still active. On addon reload negotiate a new stream or epoch; disabling AWQP clears or invalidates client view (not stale displayed as authoritative).

Config proposal (names other than agreed abandonment policy remain provisional):

```ini
AWQuestieForAll.Enabled = 0
AWQuestieForAll.AutoSync = 0
AWQuestieForAll.Protocol.Questie = 1
AWQuestieForAll.Protocol.AlexieWoW = 1
AWQuestieForAll.AutoAcceptSharedQuests = 1
AWQuestieForAll.AllowBotQuestAbandon = controlled
```

Retain AutoSync during migration to preserve manual diagnostic mode; decide whether to retire it or map semantics to master/independent protocol switches at the release stage. Module disabled in bootstrap baseline; explicit development enablement. Invalid abandonment policy fails closed (log error, use no until corrected, not silently elevated); validate independent feature gates. Confirm when auto-accept/abandon are enabled relative to master/AutoSync. No upstream changes.

## DI.8 — Proposed incremental implementation gates

Use a new prefix for broader feature stages (QFA), not an automatic continuation of QP.4. Agree plan after missing sources are inspected. Each stage: small patch against current committed module, focused unit/adapter/Lua regressions, native Coldforge or Bloodworks build/install/conform and live acceptance; commit only after acceptance.

| Stage | Scope | Acceptance gate |
|---|---|---|
| QFA.0 | Final source and transport feasibility; extract exact core/Playerbots/renamed module; settle party scope, reserved source identity, incoming chat hooks and native operation feasibility | Verified revision manifest, source citations, 3.3.5a transport spike, no forbidden core patches |
| QFA.1 | Refactor common collector/state model, preserve existing single-objective behavior; separate recipient publication and authority, no new visible functionality | Existing regressions pass; unchanged polling and removals; standalone no-Playerbots human dependency design |
| QFA.2 | Multiple objectives, ordered atomic quest vectors; support verified NPC/item shapes then object and mixed/corrected mapping | Same-source quests 60/47; multi-kill 12, multi-item 38; item loss, sparse slots, mixed types; map icon index tests; bounded packet tests; no stale tooltip |
| QFA.3 | Human + bot party sources and ordinary group lifecycle; message 11 handling, recovery, duplicate mitigation, 10/14 as needed | Human-only party, one human without Questie, both with Questie, controlled and uncontrolled headless read-only, unrelated receiver negative; login/reload/rejoin, stale packets, disable/re-enable |
| QFA.4 | Remaining authoritative objective and lifecycle types, including explored/event, player kill, money, reputation, timer, failure, no ordinary objectives, repeatables | Quest 62; binary event with/without item counters; lifecycle independent of percentage; unknown vs zero; repeatable reaccept |
| QFA.5 | AWQP read-only wire, handshake, snapshot/delta/metadata/versioning, authenticated transport and minimal diagnostic Lua consumer (not production UI) | Atomic snapshots, sequence/gap/replay, chunking, hard bounds and malformed requests; standalone without Questie; self and party-only data after own turn-in; direct progress comparison with native Questie |
| QFA.6 | Auto-accept genuine shared quests | Eligibility, already held, completed repeatable, source item/inventory, full log, timers, config off, native confirmation, no double acceptance |
| QFA.7 | Remote abandonment | no/controlled/all matrix, ownership changed before execution, human/selfbot denial, cross-party denial, stale quest instance, source item cleanup, duplicate request, mixed batch results |
| QFA.8 | QuestieLog addon development against accepted server contracts | Independent client with normal personal log behavior and party-only/expansion/filter/dual percentages, context menu, optional Questie integration |
| QFA.9 | Integration/release acceptance | Native multiplayer compatibility, performance/load, configuration/deployment, regression and upstream-integration freeze |

QFA.2/3/4 may be reordered once mapping and transport dependencies are verified; no feature patch is authorized by the plan alone. Develop server first, but use minimal diagnostic consumer for transport acceptance before building the UI.

### Test fixtures / observed local tests

Retained archive baseline: 22 reconciliation + 12 typed reconciliation + 80 callback/tooltip + 16 QP.3 packets + 18 QP.4 packets = 148 explicit scenarios, plus simulated adapter suites; all rerun successfully in scratch. This is the archived pre-rename source, not a new live server test.

New DI probes: 18 actual Lua receiver/serializer tests and 9 tests executing reference tracker completion function with stubbed environment. Results in companion `Questie-DI-Probes.tar.gz`. Tests explicitly demonstrate observed limitations (older update overwrites, stale tooltip keys, resurrections); a passing diagnostic is not a fix. Run with `LUA=lua5.4 sh run.sh /path/to/Questie-335` or default texlua. No native client renderer, network transport, real map scheduler or actual Playerbots handler exercised.

Useful live fixtures validated in reference DB: quest 60 (item 772, 8), quest 47 (item 773, 10); both Questie item DB source arrays include NPC IDs 40,327,475,476. Quest 62 is event/exploration. Quest 12 has creature IDs 504,95; quest 38 has items 729,730,731,732. Keep player and individual bot progress deliberately different; test two humans with separate Questie installations. Do not equate testing many quests on one mob with testing multiple objectives per quest.

### Decisions / dependencies before implementation

1. Obtain source snapshots from actual pinned Sentinel checkouts, including current renamed module. Recheck scope/threads/hooks and exact native share/remove packet handling. No upstream pull.
2. Confirm ordinary party (not raids/BG/BF) initial release scope; whether genuinely random headless party bots are included in read-only projection (proposal: yes when in real party). Confirm unavailable member display and floor party percentage.
3. Agree practical standard-protocol conflict policy after feasibility check, especially whether intercepting standard human updates is possible; no upstream patches and no unapproved suppression.
4. Finalize mapping strategy, AWQP authentication/framing and config migration; accept staged development plan only then.

No implementation patches produced in this phase. The actionable blocker is source coverage for exact native handlers and Playerbots actions, not a need to change model or refresh upstream.
