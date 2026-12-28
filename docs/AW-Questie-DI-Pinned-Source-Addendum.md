# Deep Questie Integration — pinned source investigation addendum

28 December 2026 • supersedes unverified server-source feasibility sections DI.5/DI.6 and transport recommendations in AW-Deep-Questie-Integration-Technical-Design.md. All new design choices are proposals pending approval. No source changes made.

## Verified reference revisions

From the uploaded Sentinel archive manifest (`aw-questie-for-all-di-sources.tar.gz`, SHA-256 `ba90aea54a9bfb3d9aae1f17025a87bad2ce5b03fe05c44fa239bd883149285e`):

| Repository | Commit |
|---|---|
| AzerothCore | 03fe795879c9b076116d7fcbc19499dfc871a48c |
| mod-Playerbots | b7425db68d1704f5630de7ade62395b6551fd643 |
| mod-aw-questie-for-all | 068c551217a5c0eabe7dced739c5a6a4ef9cf5e5 |

These are the intended pinned revisions; no upstream update is needed. The exact renamed module archive has now been tested, not just the reconstructed QP.4 source. All 148 explicit scenarios and simulated adapter suites passed. The Lua investigation suite (18 receiver, 9 completion probes) remains valid for the same reference Questie 9.6.0-335. Still no native host build or live client transport test executed by this investigation.

## DI.5 — Native hooks and protocol transport

### Verified server hooks

`src/server/game/Scripting/ScriptDefines/ServerScript.h:26–85` exposes:
- CanPacketReceive(WorldSession*, WorldPacket const&) — reject or allow a valid incoming packet.
- CanPacketSend(WorldSession*, WorldPacket const&) — reject or allow outgoing socket packet.
- OnPacketSent(WorldSession*, WorldPacket const&) — observe packet even for a headless session.

Crucially, `Server/WorldSession.cpp:308–314` calls OnPacketSent **before** checking the socket. CanPacketSend runs only after that check (352–357). Thus a bot share notification can be observed without a socket. `WorldSession.cpp:460–465` invokes CanPacketReceive before normal logged-in handler. The pinned Playerbots module itself uses the same two hooks (`src/Script/Playerbots.cpp:409–440`). No infrastructure patch required for observation.

`Handlers/ChatHandler.cpp:63–67,186–204,254–292,364–365`: CMSG_MESSAGECHAT begins uint32 chat type, uint32 language. LANG_ADDON is valid on PARTY, RAID, GUILD, BATTLEGROUND and WHISPER, gated by CONFIG_ADDON_CHANNEL. For WHISPER, destination is a C string before message C string. Normal addon message body (prefix + tab + payload) is rejected over 255 bytes. Core addon and regular chat flood handling and its own addon command parser precede the ordinary chat hooks. The client cannot supply sender GUID: player identity is session-derived. Party and whisper paths invoke boolean PlayerScript hooks before relaying (ChatHandler.cpp:451–472; Player.cpp:9616–9641); guild, raid and battlefield have destination-specific hooks too. CMSG_MESSAGECHAT is PROCESS_THREADUNSAFE, handled on world thread in normal sessions (Server/Protocol/Opcodes.cpp:280). Native share is THREADUNSAFE; native accept and abandon are PROCESS_INPLACE (524,535,544); still defer all new mutations to established post-map world update. World.cpp:1255,1356 confirms map update precedes world scripts. Never rely on hook/plugin ordering.

### Proposed authoritative AWQP transport

Use reserved prefix `AWQ` (candidate, confirm against addon ecosystem). Client sends self-targeted WHISPER. The server consumes reserved prefix in normal validated chat routing (PlayerScript::OnPlayerCanUseChat whisper overload), verifying target == sender and sender has connected non-headless session. Return false to prevent relaying even malformed requests. Consume/reject reserved prefix in other accepted addon channels using group/guild/etc overloads. Verify no bypass; if early CanPacketReceive filter needed, implement bounded parsing of copies, explicitly retain original packet cursor, config checks and rate limits, do not inadvertently bypass core Warden/chat validation; do not filter unrelated prefixes. Local self-spoofed client messages must also be consumed, never echoed as server messages. Requests carry no trusted sender ID; bind authority to server session and player identity. Use separate ingress and egress logical message directions. Native AddonChannelCommandHandler already uses self-targeted SMSG_MESSAGECHAT WHISPER with LANG_ADDON (Chat.cpp:1032–1037), so there is concrete precedent. It reserves prefix AzerothCore, not AWQ.

Outbound: targeted ChatHandler::BuildChatPacket with recipient's own GUID in sender and receiver, then WorldSession::SendPacket. Client accepts AWQP server responses only from local character name and WHISPER transport, plus negotiated session/epoch. Other clients cannot spoof server-supplied sender identities; still prove self-targeted CHAT_MSG_ADDON event in real client and test malicious cross-player and self-forged ingress. No cryptographic guarantee against controlling one's own Lua UI; never grant server privileges from payload claims. Core-specific prefix interception and sender checks are enough for cross-client routing if proven. Configuration disable and invalid version handling must be fail closed. Do not use generic GM command protocol or elevated permissions.

For bounded framing use complete wire message <=255 bytes including prefix and tab. Propose <=240 bytes entire wire until validated client budget; exact field encoding/chunking agreed after diagnostic. Client/server can carry logical snapshots split into chunks with version, epoch, sequence, bounded assembly; not required in transport spike. Use server-side rate limits, per-request identity and queue bounds, with no action on unknown/malformed/unauthorized messages. Own-addon prefix must never be relayed to third parties.

### Standard Questie duplicates

Existing group and whisper hooks provide the technical **ability** to intercept human-generated standard Questie addon messages without patching AzerothCore. That does not justify blocking all of them. Unmodified Questie 9.6 still cannot distinguish client from server ordinary quest messages with same sender identity, and late updates are real, as prior tests proved. Proposed staged policy:
1. Retain standard native forwarding initially, publish authoritative snapshots/deltas, and measure duplicates.
2. If needed, decode and selectively suppress only successfully covered standard party update/removal or full-log entries, not requests, unsupported data, unrelated channels or other addon versions; mixed full log needs safe decode/re-encode or let it pass. No filtering until exact supported range and authority proven, no global block. Consider outbound per-recipient filtering only if identity of module-origin vs forwarded packet can be distinguished without relying on hook ordering/thread-global flags.
3. AWQP stays authoritative without relying on standard Questie cache. Optional Questie fork can add priority handling if required; do not claim absolute consistency for unmodified Questie where duplicate messages still pass.

### Native quest state and metadata

Prior archived interfaces correspond to pinned source. Active slots, QuestStatusData, reward/abandon notifications remain appropriate. Reward hook OnPlayerCompleteQuest invoked after actual reward (PlayerQuest.cpp:903), not simply ready status. OnPlayerQuestAbandon invoked after normal active-state removal but before slot clear (QuestHandler.cpp:425–446); collect after native handler returns; only immutable IDs queued from hooks. Some existing Playerbots actions directly use AddQuest or RemoveActiveQuest and bypass the acceptance or abandonment hook, so periodic state comparison remains mandatory. Track failure and ambiguous removal independently; unknown is not “abandoned.” Need handle repeatable quest instances and same-tick changes robustly; if exact cause unavailable, report unknown. Never depend exclusively on hooks.

Quest text localization without Questie proven: `Entities/Creature/GossipDef.cpp:388–402` uses GetSessionDbLocaleIndex, sObjectMgr->GetQuestLocale and ObjectMgr::GetLocaleString for title, description, objectives, area description. Native quest packet honors QUEST_FLAGS_HIDDEN_REWARDS (416–422); likewise respect hidden reward visibility in AW metadata. Own log uses native local metadata where available; request remote-only data on demand only for relevant party quests, scoped by locale, bounded chunking. Do not publish historical/private quest logs outside party.

## DI.6 — Native shared-quest handling

### Existing Playerbots action

Playerbots already registers CMSG_PUSHQUESTTOPARTY from master's incoming packets (Bot/PlayerbotAI.cpp:232–240; Script/Playerbots.cpp:433–439; Bot/PlayerbotMgr.cpp:1609–1628). QuestStrategy invokes AcceptQuestShareAction (Ai/Base/Strategy/QuestStrategies.cpp:12–17). That action (Ai/Base/Actions/AcceptQuestAction.cpp:102–165) reads quest ID, checks divider and CanTakeQuest, tells master accept and clears divider, then calls CanAddQuest and AddQuest(qInfo, master), checks completion, casts source spell.

This explains why master sharing may already work, but also why it is not equivalent to our requirements:
- Trigger comes from the particular bot master's incoming share packet, not every actual eligible recipient's native offer. Another human party member's share may not reach that action.
- It uses master rather than verified divider sharer.
- Accept response sent before CanAddQuest; can produce misleading result.
- Direct AddQuest bypasses normal AddQuestAndCheckCompletion accept hook and selected native checks. Do not duplicate or reuse this action for our extension.
- Existing Playerbots action may remain active even if AW AutoAcceptSharedQuests=0. The setting disables **our additional automatic acceptance**, not every pre-existing native/Playerbots autoaccept mechanism. If user requires global prohibition, separate design decision needed.

### Native share path and safe extension

`Handlers/QuestHandler.cpp:529–602`: native push checks sharer CanShareQuest; enumerates same-map party, checks status/eligibility/log space/BG sharing/busy divider, sends standard responses. For ordinary pending offers it sets recipient Divider to sharer GUID, sends SMSG_QUESTGIVER_QUEST_DETAILS with recipient GUID as first packet field. `Entities/Creature/GossipDef.cpp:404–411` packet leading fields are questgiver GUID, recipient Divider GUID, quest ID; then localized strings and metadata. For autoaccept quest, core may already add it; auto-complete/zero-method delivery uses request-items path rather than ordinary pending offer. PARTY_ACCEPT confirmation is different (native CMSG_QUEST_CONFIRM_ACCEPT and separate rules); it is not the ordinary explicit share.

Recommended implementation:
- Observe actual outbound SMSG_QUESTGIVER_QUEST_DETAILS via new module's OnPacketSent hook, which fires on headless sessions. Filter by ready headless session, leading GUID == that recipient, nonempty player Divider and quest ID, copy only immutable subject/sharer/quest ID + offer token. Match originating actual CMSG_PUSHQUESTTOPARTY context where needed (before native handler, observation only; must additionally see actual successful offer). An observed real pending offer is necessary; neither incoming share alone nor matching quest IDs constitutes permission. Never autoaccept generic questgiver dialog.
- Defer processing to appropriate world-thread stage; re-resolve both players and latest still pending offer (divider, same-map party, sharer still holds/shareable, alive, genuine active bot AI, target not already holding, CanTakeQuest, CanAddQuest, source item restrictions). Bound offer lifetime, deduplicate, invalidate on logout/group change/new offer and avoid stale different-quest offer reusing same sharer divider. Verify against real acceptance and Playerbots action already queued. If already accepted, no additional action or duplicate result; if native/Playerbots handling changed divider, cancel. Avoid claiming exact share association from divider alone (it is only GUID, no quest ID). Track observation generation/actual offer as well.
- Use the **normal** bot session `HandleQuestgiverAcceptQuestOpcode`, not raw AddQuest. Native request layout (QuestHandler.cpp:113–118): ObjectGuid sharer, uint32 questId, uint32 unknown (zero proposed; validate). Handler validates giver/shareable, interaction, sellable source items, CanTakeQuest, CanAddQuest; runs AddQuestAndCheckCompletion, source spell, native responses. Questgiver player interaction checks both alive (Player.cpp:2099–2115), object lookup uses same map (ObjectAccessor.cpp:165–175,253–255). Caller must independently validate pending offer and party, since native accept itself does not fully bind quest ID to divider. Preflight CanAddQuest before invoking handler to avoid premature native ACCEPT response on inventory failure. Result only once actual active slot or confirmed auto-complete/reward is observed; return no false success.
- Do not bypass native auto-complete/reward cases by auto-rewarding. Document behavior where no pending quest acceptance exists. Define whether optional PARTY_ACCEPT confirmation automation is required separately; preserve existing core behavior.
- Existing Playerbots master action may process queued shares before or after our action; normal world-thread execution, pending-divider check, acceptance-instance validation, and dedup are required. Test concurrent native handling, same-sharer next offer and delayed queued actions (different quest), and different human sharer. Never depend on relative script order. If a race cannot be solved without upstream modification, stop, report, and choose narrower safe enhancement rather than mutate eligibility or bot queue internals arbitrarily.

Thus source establishes a **plausible no-patch route**, not a proven live autoaccept implementation. No claim that all edge cases are settled.

## DI.6 — Remote abandonment (confirmed viable native route)

`Handlers/QuestHandler.cpp:400–448`, `Server/Packets/QuestPackets.h:182–190`, `QuestPackets.cpp:113–116`: normal removal uses one-byte quest log slot. It refuses when source item cannot unequip, removes timed quest, updates PvP state, removes source/quest items and active state, timed achievement, abandonment hook and optional quest tracker, clears slot and updates achievement. Reward history is not explicitly removed.

Playerbots already calls this normal handler in `src/Ai/World/Rpg/Action/NewRpgBaseAction.cpp:534–538,569–573,596–600`, using WorldPacket(CMSG_QUESTLOG_REMOVE_QUEST), one uint8 slot, constructing WorldPackets::Quest::QuestLogRemoveQuest, Read(), then bot session HandleQuestLogRemoveQuest. Reuse the same native mechanism. Do not use Playerbots DropQuestAction, which manually clears slot, removes rewarded and active quest and bypasses normal clean-up (Ai/Base/Actions/DropQuestAction.cpp:15–69). This would wrongly alter historical rewards in some cases.

Design:
- Request comes from authenticated AWQP session. At execution re-check master enabled, allow policy, non-headless requester, current ordinary party, actual target headless and active bot AI, current connection/quest instance, target log slot for requested quest ID. Compute slot server-side immediately before call; never trust client slot. Confirm result via post-call state comparison. If source item cannot be removed, leave quest and report failure. No SQL/direct quest field changes.
- no: always deny; controlled: require exact requesting player's manager membership. all: any genuine ready headless party bot. Confirm controlled random bot extension separately: Playerbots forwards master packets to active random bots with AI master == requester, but AI master can be assigned dynamically by group logic. Prefer strict manager membership initially; never grant control based solely on party leader, account prefix or mere AI presence. Human selfbots have non-headless sessions and must be rejected.
- Batch targets processed individually, stale instance token rejected (including repeatable reaccept), idempotent request IDs. See prior policy spec. Confirm no effect on ordinary personal game abandonment, existing playerbots commands, unconfigured realms. No need for AzerothCore/Playerbots patch for this handler invocation.

## Revised QFA.0 gate: diagnostic-only transport and share observation

Recommend first implementation patch be a diagnostic layer separate from existing QP.4 behavior:
1. A small pure protocol parser/encoder for AWQ versioned probe (PING/PONG, bounded correlation ID). No quest writes, commands or metadata.
2. Server script hook or validated PlayerScript chat hook consumes reserved prefix, verifies self-targeted WHISPER and logs counters (not arbitrary untrusted content); returns targeted self-sender PONG using server session. Reject all other AWQ directions/contexts. Enable only on development realm; respect CONFIG_ADDON_CHANNEL and master switch. No AWQ payload forwarded.
3. Separate read-only outbound quest offer observation for eligible headless sessions. Report actual offer GUID/divider/quest ID and whether existing Playerbots subsequently accepted it, to GM diagnostics/log at bounded rates. Never accept or abandon for this spike.
4. Include simulated parser tests (correct prefix, wrong prefix, malformed/truncated, oversize, wrong direction, invalid/foreign target, no action when disabled, rate limit) and existing module tests. Actual client check via a small diagnostic Lua addon or /run callback; use 2 online human clients to test protected self-source. No persistent production UI.
5. Live acceptance on Coldforge: native addon ping with self sender, unrelated player spoof ignored/blocked, unrelated addon traffic/Questie unaffected, enabling/disabling works, share A -> own AltBot/ClassBot and B -> A's bots, with pre-existing native action results and pending divider observed, full log/already held/ineligible etc. No writes from probe.
6. Only after live acceptance freeze AWQP v1 framing and implement QFA.1 onward. First read-only module refactor and test independently from mutating features. QFA.6/7 native management remain later, each separately enabled and tested.

Subject to user's approval, retain ordinary non-raid/non-BG party scope for first release, include all genuine online party members for read-only reporting, keep Questie optional, maintain floor of mean unrounded compatible individual percentages. Retain strict manager membership for controlled mode until controlled random-bot definition is explicitly agreed; all mode remains operator opt-in. Need decide how display unknown unavailable holders and whether standard Questie duplicate filtering warranted after live test. Keep current pinned upstream revisions.

**Status conclusion:** server source investigation is now complete for these feasibility paths. The QFA.0 live transport/offer-observation spike is outstanding, not a blocker requiring missing uploaded source or upstream patches. Final implementation contract remains subject to actual client behavior and acceptance. No production patches have been made.
