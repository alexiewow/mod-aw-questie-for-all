# AlexieWoW Questie for All

QFA.3 automatically reports supported actual quest progress for every
ready human or headless member of an ordinary party to its human clients.
No source addon or Playerbots manager is required. Native Questie full-log
requests trigger targeted server snapshots in addition to ordinary deltas
and periodic recovery. QP.2's manual GM diagnostics remain available.
The bridge uses the tested Questie-335 9.6.0-335 (comms version 5) protocol.
It does not change quest progress, issue SQL or require changes to Questie.
See the QFA.3 section below for current acceptance and scope; the older
stage sections record historical behavior where superseded.

## Build and configuration

Keep the directory name `mod-aw-questie-for-all` under the core's
`modules` directory. Use the static `--mod-set=all` Bloodworks development
build with Playerbots. Install and conform before starting the new
worldserver. The defaults in `conf/aw_questie_for_all.conf.dist` are both
off:

```ini
AWQuestieForAll.Enabled = 0
AWQuestieForAll.AutoSync = 0
```

Enable both on Bloodworks only. For manual diagnostics, enable only the
master switch. The core addon channel must also be enabled. QFA.3 no
longer requires the Playerbots manager API for automatic synchronisation;
it uses ordinary core party membership and session readiness. No changes
to the pinned AzerothCore or Playerbots sources are required.

## QP.4 automatic synchronisation (historical baseline)

- Once per roughly one second on the world thread after map updates, read
  current quest slots of online, headless bots managed by an online human
  in the same non-raid party. AltBots, ClassBots and other explicitly
  player-added bots managed by that player qualify; autonomous random
  bots and unrelated/ungrouped bots do not. Selfbots are not headless.
- QP.4 supports active (incomplete or complete) quests with one counted
  objective: a positive NPC in slot zero (the accepted QP.3 KILL predicate)
  or a single required item in any item slot. KILL+CAST creatures are
  accepted as in QP.3; item collection does not require either flag.
  Item progress is read from the core's stored quest status ItemCount
  using a const map lookup, not inferred from inventory contents.
  Creature progress still uses the verified quest-log counter.
- Mixed/multiple objectives, object counters and separately represented
  exploration/event, player-kill, reputation and money requirements
  remain deferred. Questie snapshots replace a quest's objective array
  and map tooltips use objective indices; broader support needs verified
  index mapping for mixed/unsupported types. Bot-only quests are included
  as well as shared quests.
- The wire includes the objective type (monster `m` or item `i`).
  Questie itself registers item source tooltips using its own database;
  no creature-loot data is copied or maintained by the server bridge.
  A change of objective type or entity ID removes stale registrations
  before a new snapshot is sent.
- Send a snapshot (message 12, WHISPER) for a new objective, a delta
  (message 1, PARTY) for changed progress, and a removal (message 2,
  WHISPER) when the quest or eligible bot disappears. Each packet is
  sent only to the particular human party member. Caches are per human
  recipient. No Player*, Group* or session pointer is kept between polls.
- Ordinary unchanged polls do not send duplicate updates. Every 30
  polls (roughly 30 seconds) a recovery snapshot re-advertises active
  objectives, including after an addon /reload or missed first packet.
  This stage does not interpret incoming Questie full-log requests.
- Turning AutoSync or Enabled off reconciles existing entries to empty
  provided the core addon channel is still enabled. With the core addon
  channel off, no packets are sent; cached removals resume if the channel
  is re-enabled. A disconnected client loses its server-side cache.
- Synthetic `.awqp show`, `.awqp update` and `.awqp remove` are blocked
  while automatic sync is active to avoid injecting fictional progress.
  `.awqp list` is still available to a GM.

## Bloodworks QP.3 acceptance

Use the unmodified Questie 9.6.0-335 addon, with actual AltBots and
ClassBots in a regular non-raid party. Use Kobold Camp Cleanup (quest 7,
Kobold Vermin entry 6, eight kills) or another simple supported kill
quest. Reopen the NPC tooltip after each action; compare the reported
values with the bot's real quest progress (not only your progress).

1. Add the bot to your party and verify its real initial count is shown
   without a manual command. Give Questie time to initialise; allow a
   recovery snapshot (roughly 30 seconds) if necessary.
2. Kill quest mobs together. Confirm the bot's count changes within
   roughly one second of real credit and reaches 8/8 upon completion.
3. Turn in or abandon the quest and check that its tooltip entry
   disappears. Reaccept if possible; verify a new current snapshot.
4. Test with both an AltBot and a ClassBot, and a second human party
   member. Only the eligible bots should appear for each human; unrelated
   humans must receive nothing. An autonomous random bot is excluded.
5. Remove/log out one bot while the other remains in the party. Its
   entries must disappear while the other bot's entries are retained.
   Also test disbanding the party and rejoining with a bot.
6. With unchanged progress, /reload the client UI. Expect the initial
   state to reappear within roughly 30 seconds (longer under server lag).
7. Turn AutoSync off via conformance/config reload, keeping the addon
   channel enabled. Check that entries disappear and stay absent. Turn
   it back on and verify fresh real progress.
8. Check that the diagnostics cannot inject synthetic data with AutoSync
   enabled and that the QP.2 commands still work with AutoSync off.

The actual game UI and delivery of GUID-based packets after bot departure
are part of live acceptance; offline tests cannot verify them.

## Bloodworks QP.4 acceptance

Use Wolves Across the Border (quest 33, Diseased Wolf Pelt 50432, eight
required) with a human, an AltBot and a ClassBot. The supplied Questie
9.6.0-335 database maps the pelts to NPC entries 69 and 299.

1. Log in/add both bots with the quest active. Hover a wolf or the item.
   Confirm the actual individual pelt counts, including zero or existing
   progress, without manual commands.
2. Loot pelts and reopen the tooltip. Each bot's count must track its
   own awarded quest-item credit, not all wolf kills. If possible remove
   one pelt and check a decrease, including after a completed objective.
3. Complete/turn in the quest. Each bot should display 8/8 on completion
   and disappear after its own turn-in.
4. Verify reload/login recovery and remove one bot while the other
   remains in the party; its item and creature entries should disappear
   without affecting the other bot.
5. Recheck a single-creature kill quest to guard the accepted QP.3 path.

## QP.4 one-shot diagnosis (updated in QFA.3)

With a GM targeting a nearby human or headless party member, run
`.awqp inspect 33` (or `.awqp inspect 7` for Kobold Camp Cleanup).
One world poll later, the QFA.3 trace reports recipient session status,
ready/headless party source status, actual quest status and objective eligibility, including objective type, slot, entity ID and
actual count. If the exact quest qualifies and automatic sync
is enabled, it queues one genuine snapshot to the requesting GM using
the same packet builder as automatic sync. It never changes actual quest
progress or the publication cache. If the command only prints the
queue acknowledgement, the world-poll/recipient path needs investigation.

## QP.2 diagnostics (AutoSync = 0)

As an in-game GM, select a nearby headless bot in your non-raid party.
Use `.awqp list` to find a shared single-creature quest, then
`.awqp show ID 3`, `.awqp update ID 5`, `.awqp update ID 8`, and
`.awqp remove ID` (adjust counts to match its objective).
Only the requesting GM is sent the synthetic data. Reopen the tooltip
after each step. These diagnostics do not classify bot types or change
any actual progress. If the bot is gone, reload the client UI to clear
temporary diagnostic state.

## Offline regression tests

```sh
sh tests/check-wire.sh /path/to/Questie-335
sh tests/check-adapter.sh
```

The first test requires a trusted, extracted copy of the addon, a C++20
compiler and texlua or Lua 5.3/5.4 (set LUA to the executable name if
necessary). It runs the QP.2 wire regression, QP.3 state reconciliation,
QP.4 typed-objective reconciliation and actual addon receive/tooltip-cache
code using simulated WoW APIs. The QP.4 fixture uses the supplied addon's
actual Diseased Wolf Pelt database row and verifies both item and wolf
source tooltip registrations, updates, loss and removal. The second compiles the module against small simulated
core interfaces (no Playerbots manager required in QFA.3) and exercises
party selection, real-counter reads, dispatch, cleanup and refresh.

These tests are not a full AzerothCore build, do not execute the real
map scheduler, and do not verify network delivery or rendering in WoW.

## QFA.0 development-only protocol and quest share probes

The QFA.0 patch adds two read-only diagnostics without changing QP.4
synchronisation. The provisional AlexieWoW quest protocol reserves the
case-sensitive addon prefix `AWQ`. Client messages with that prefix are
consumed rather than relayed in the core-supported addon chat channels,
even when the development probe is disabled. Other addon prefixes and
ordinary chat are not changed.

The probe is off by default. Enable it on a development realm only,
keeping your existing AutoSync value:

```ini
AWQuestieForAll.Enabled = 1
AWQuestieForAll.DevelopmentProbe = 1
```

Build/install and conform the realm with the new .conf.dist. The module
log should report `AWQuestieForAll QFA.0 v1.0 initialised - development probe enabled`.
No changes to the core or Playerbots are required.

### AW protocol transport acceptance

Requires the core addon channel and an in-game GM account. This probe is
not a production protocol implementation and does not need Questie or
QuestieLog. In the 3.3.5a client, run these two separate chat commands
(the first registers a temporary receiver until /reload):

```lua
/run AWQProbe=AWQProbe or CreateFrame("Frame");AWQProbe:RegisterEvent("CHAT_MSG_ADDON");AWQProbe:SetScript("OnEvent",function(_,_,p,m,c,s) if p=="AWQ" then print(p,m,c,s) end end)
/run SendAddonMessage("AWQ","1\tPING\tdev-001","WHISPER",UnitName("player"))
```

Expect exactly one `AWQ 1 PONG dev-001 WHISPER <your character name>`
event (tabs are displayed as whitespace), not a relayed PING. Try again
with a different nonce after at least one second. The case-sensitive
nonce must be 1–24 ASCII letters, digits, hyphens or underscores.

- Repeat with a normal non-GM account: expect no response or echo.
- From a GM, send `1\tPING\tdev-002` to another player instead of
  yourself, or send it to PARTY with a party member also running the
  temporary receiver: no response or relay.
- Try `1\tPONG\tfake`, `2\tPING\tdev-003` or an invalid nonce:
  no response or relay. In particular a second client must not receive
  forged PONG messages sent with the reserved prefix.
- With DevelopmentProbe off (or the master switch off), no response or
  relay; with the core addon channel off, no response.
- Recheck Questie tooltips and normal addon/chat traffic. No change to
  existing Questie traffic is intended.

The probe replies at most once per 250 ms globally, not per player. This
is a bounded GM diagnostic, not the production request rate limiter.

### Native quest share observation acceptance

With DevelopmentProbe enabled, a human should join an ordinary
non-raid party containing an eligible headless bot who does not yet have
a shareable quest held by the human, and share it via the native quest
log. Check the worldserver module log for:

```text
QFA.0 share offer: bot=... sharer=... quest=... ready=... sharer-ready=... same-party=... pending-divider=... held=...
```

The packet observation identifies an ordinary native DETAILS packet from
the core's quest-share path (recipient's own GUID, distinct player
divider/sharer GUID, quest ID). The GUIDs in the log are low player
counters. The other fields are observed on the next roughly one-second
world poll; they may differ from the moment of the offer. In particular
`held=true` with `pending-divider=false` may indicate that native
Playerbots already accepted, not that this probe accepted the quest.

Repeat with a player-added AltBot/ClassBot, and if available a second
human sharer who is not the bot's controller. A bot already holding the
quest, ineligible for it, with a full log, or without a genuine offer
should not yield an ordinary DETAILS observation. NPC quest windows
and human recipients should not be recorded. Auto-complete/request-items
and party-accept confirmation packets are explicitly out of scope.

The probe never accepts, declines or abandons a quest, never changes a
divider, and never changes QP.4's publication cache. Its queue holds
only GUIDs/quest IDs (up to 64 per world poll); overflow is logged, and
reload or disabling the probe discards pending observations.

### QFA.0 offline regression

```sh
sh tests/check-wire.sh /path/to/Questie-335
sh tests/check-adapter.sh
sh tests/check-probe.sh
```

The third test compiles the actual new probe source against simulated
pinned core interfaces and verifies request parsing, filtering, GM-only
self-whisper response, throttle, native packet selection, queue bounds,
world-poll observations, reload/disable and no quest state mutation.
A native AzerothCore build and the two in-game acceptance tests above
remain required.

## QFA.1 common quest-state collector (no behaviour expansion)

QFA.1 separates core data acquisition from the existing QP.4 wire
compatibility policy. The common value model records occupied quest-log
slots, lifecycle, template availability, original counted NPC/gameobject
and item slots (including malformed slots), actual counters and markers
for auxiliary requirements. Unknown item progress is distinct from zero;
raw counters are not clamped. NPC/gameobject IDs retain their signed core
representation, and slot numbers are not Questie objective indices.
Exploration/event, reputation, PvP and money progress is not yet collected
as counted objectives; their presence is retained for compatibility checks.

The existing party scope and manager-owned bot selection are unchanged.
The state is transient, read on the same world poll, retains no live
pointers, and is not a second publication cache. `ProjectLegacy` remains
the sole automatic publication policy. In particular, mixed/multiple
objectives, human quest sources and party-only *human* quests are not
newly advertised, and no AW protocol quest-state message or share/abandon
functionality is introduced. QFA.0's probes are unchanged. Manual QP.2
commands retain their existing predicate; the QP.4 inspection uses the
new state/projection, with a named lifecycle rather than numeric status.

The startup log now includes:
```text
AWQuestieForAll QFA.1 v1.0 initialised - common quest-state collector, QP.4 compatibility projection
```

Run all three offline test scripts as before. The adapter test additionally
checks the common model (raw mixed and multiple slots, zero vs unknown,
missing templates, lifecycle, scope, no mutation) and compares its legacy
projection with the pre-QFA.1 rules across 30,000 deterministic generated
quest shapes, statuses and counter values. This is not a native build or
performance benchmark. No configuration changes or upstream patches are
required.

For native Bloodworks acceptance:

1. Confirm the QP.4, QFA.0 (if enabled) and QFA.1 startup entries.
2. Repeat a known simple counted kill quest and item quest, including
   independent bot progress, completion, and tooltip removal after a
   turn-in/abandon. Check the scoped `.awqp inspect QUEST_ID` on a
   selected managed bot; lifecycle should be named in the trace.
3. Confirm both humans in an ordinary party still receive the eligible
   bot data, and departure/rejoin produces removal/restoration. Verify
   that a human quest source is not newly advertised by this module.
4. Test a mixed or multi-objective quest on a bot. It should remain
   unpublished in QFA.1; inspection may show no compatible candidate.
5. With DevelopmentProbe enabled, repeat the QFA.0 AWQ self-whisper
   PING/PONG. A genuine native quest share should still be observed and
   must not be automatically accepted by this module.

See `docs/AW-Questie-DI-Quest-Share-Policy.md` for the accepted future
automatic acceptance policy, not implemented in this release.

## QFA.2 verified multi-objective Questie projection

QFA.2 extends the QFA.1 counted-slot collector to publish complete,
ordered arrays of multiple creature and/or item objectives for managed
headless bots in ordinary parties. Existing single-objective QP.4
eligibility is unchanged. Human sources, autonomous bots, exploration,
gameobject counters, spell/kill-credit remapping, reputation, PvP,
money and the AW quest-state protocol remain outside this stage.

### Objective identity and ordering

Questie indexes objectives according to its corrected client database,
not by AzerothCore's original template slot. The small compiled
interoperability index in `src/AWQuestieMultiLayouts.inc` contains only
numeric quest IDs and ordered, typed target signatures for 1,571 eligible
multi-objective layouts from the supplied Questie-335 9.6.0-335 database,
after classic/TBC/WotLK, 3.3.5/AzerothCore and faction quest corrections.
Positive entries designate NPC IDs; negative entries designate item IDs.
This is not a replacement quest database and contains no progress,
counts, names, quest text or drop/source data. Only layouts agreeing
between Alliance and Horde correction paths are retained.

The projection checks the actual live template and counters against the
entire expected signature, maps by unique typed identity, and orders
the result by Questie's objective index. A missing or extra objective,
duplicate target, unrecognised layout, unsupported requirement, unknown
progress, invalid counter or oversized snapshot withholds the whole
multi-objective quest. We retain the QP.4 legacy projection separately
so established single-objective behaviour is not changed. The new
layout index is pinned to the tested addon data, not assumed valid for
arbitrary Questie databases. The generator and byte comparison in the
wire regression detect differences in a supplied addon revision; a
live alternate addon version is not negotiated in this stage.

Every change publishes the complete vector. Small updates use Questie
message 1; if an update exceeds the 255-byte addon-message limit, use a
compact complete message 12 snapshot instead. Never split the quest
into partial vectors. If even a snapshot does not fit, withhold it
rather than truncate it. Reconciliation removes old tooltip registrations
(message 2) before a changed/reordered/shrunk vector is re-advertised.
Existing timeout recovery and per-recipient delivery remain unchanged.

No new configuration settings are needed. On startup look for:

```text
AWQuestieForAll QFA.2 v1.0 initialised - verified multi-objective Questie projection
```

### Bloodworks acceptance

Use the existing two human clients with the pinned Questie version and a
managed AltBot/ClassBot in their ordinary party. The supplied addon has
the following candidate layouts; verify real quest eligibility and core
template/counter parity using `.awqp inspect QUEST_ID`.

- Protect the Frontier (52, Elwynn Forest, minimum level 7 in the
  supplied database): Prowlers (118), Young Forest Bears (822).
  Actual template counts should be 8 and 5 respectively. This is the
  first recommended early Human test.
- The People's Militia (12, Westfall): Defias Trapper (504) and
  Defias Smuggler (95), both kill counters.
- Westfall Stew (38, Westfall, minimum level 9 in the supplied database):
  four item IDs 729, 730, 731, 732, each with its own actual counter.
  Do not infer counter identity from the order of quest description text.
- Claws from the Deep (279, Wetlands): NPC 1024 and item 3618;
  useful for later mixed kill/item live acceptance.

1. Give the selected quest to the bot and ensure both objective counters
   are known (zero is fine). Check the targeted GM command
   `.awqp inspect 52`: it should report an eligible QFA.2 multi
   projection and the two actual counters.
2. Hover a Prowler and a Young Forest Bear. Both human clients should
   see the bot's real progress on the appropriate objective. Kill one
   Prowler and verify its counter changes without changing the bear
   counter. Kill one bear and verify the reciprocal behaviour.
3. Repeat with Westfall Stew when convenient: loot individual quest
   items, hover each bag item or source creature, verify individual
   counters and ensure unchanged objectives do not disappear.
4. Complete, turn in or abandon the quest on the bot. All its objective
   registrations should be removed, without removing other party members'
   data or other quests on the same bot. Log the bot out and back in
   with the quest still active to verify removal/rejoin in a separate test.
5. Recheck a single-objective quest (Kobold Candles/Gold Dust Exchange
   or a simple kill quest), native human Questie progress and QFA.0
   PING/PONG. On client /reload, allow the existing recovery snapshot.

The offline wire tests now regenerate the index from the pinned addon
and compare it byte-for-byte; they exercise the actual Questie receive
and tooltip registration callbacks for complete vectors, item sources,
unchanged objectives, removals, shape changes and compact fallback.
The simulated adapter checks the server state-to-wire mapping even for
sparse/reordered slots. These are not a native build or live client
objective-order validation. The optional mixed quest is a candidate
for live validation, not claimed as tested on Bloodworks.

## QFA.3 party-wide sources and request-driven synchronisation

The current source scope is every ready member of a normal, non-raid,
non-battleground/non-battlefield party, human or headless (including a
random bot if actually in that party). Ownership and source addon presence
are irrelevant to this read-only operation. No own-quest packets, no
out-of-party or headless-recipient deliveries, no quest mutation. The
QFA.2 projection and its pinned objective-layout restrictions are unchanged.
This is not yet the complete AWQ party catalogue or QuestieLog protocol.

Once each world poll (approximately one second), existing reconciliation
sends initial state, changes and scoped removal. New sources/recipients
receive their initial supported state without waiting for progress; a
changed party GUID forces refresh, and the login hook queues a refresh.
An addon reload need not disconnect: Questie-335's initialisation calls
`QC_ID_REQUEST_FULL_QUESTLIST` once group membership is detected. The
standard `questie` prefix, addon language and party/party-leader chat
hook are observed without changing native traffic. The bounded reader
recognises the actual b89 comms-v5 message-11 three-field envelope, in
any field order, and rejects unrelated/malformed packets. No client
quest progress, target name or arbitrary request data is trusted.

The map/session chat hook only queues the sender GUID in a mutex-protected
set (maximum 1024 distinct pending requests per world poll); the world
thread revalidates membership and readiness and reads actual state. A
request forces full supported snapshots to that requester, bypassing
change detection, with one forced request refresh per two world polls
and deferred/coalesced requests during cooldown. Unchanged normal polls
remain silent. The 30-poll recovery still repairs missed or unsupported
requests, including queue overflow; no reliable delivery acknowledgement
exists in standard Questie. A party change can independently refresh the
catalogue. Disabling the addon channel suppresses sends; disabling the
module reconciles its own existing published entries when possible.

Native Questie requests, responses and updates remain unmodified, including
unsupported quests the server does not represent. A native and server
snapshot for the same sender/quest with matching counters are idempotent
in the tested Questie receiver; standard Questie has no server-authority
marker, so different client/database state or delayed native messages can
still temporarily disagree. The eventual AWQ protocol will have explicit
server authority and a complete catalogue. Only the pinned Questie-335
request format is verified. No upstream or addon changes are needed.

No new configuration keys. The comment-only .conf.dist update explains
changed source scope. Keep the existing Enabled/AutoSync settings and
core addon channel. Startup:

```text
AWQuestieForAll QFA.3 v1.0 initialised - party-wide sources and Questie full-log requests
```

With existing DevelopmentProbe enabled, the world log reports
`QFA.3 full-log refresh: recipient=Shooter supported quests=N` for a
processed request/login refresh; this is not a GM-only request feature.
`.awqp inspect QUEST_ID` can now target a human or headless member; manual
synthetic diagnostics remain headless-only and blocked during AutoSync.

### Bloodworks QFA.3 acceptance

1. Use Shooter, Pally, and Alt in the existing ordinary party. Give Pally
   and Alt at least one supported quest (e.g. Kobold Candles, Gold Dust
   Exchange or Protect the Frontier), preferably with distinct counts.
   Disable Questie on Pally and reload Pally. Keep Questie on Shooter.
   Check Shooter's item/creature tooltips: both Pally and Alt should be
   present, including quests not held by Shooter where Questie provides
   the corresponding tooltip. Target Pally or Alt and `.awqp inspect ID`
   if needed; no progress is fabricated and no new config is needed.
2. Without progressing any quest, `/reload` on Shooter. Both Pally and
   Alt's current progress should return promptly after Questie completes
   initialisation (normally within one or two world polls, not a 30-second
   recovery). Check the QFA.3 refresh line in the worldserver log. Repeat
   one rapid reload; delayed/coalesced requests should still recover.
3. With Questie still disabled on Pally, collect an item or kill a quest
   mob on Pally. Shooter should see the actual changed count, including
   separate objectives; Alt's data should remain correct. Abandon or turn
   in a supported quest on Pally and verify only that character's quest
   disappears. Reaccept if convenient.
4. Enable Questie on Pally, reload both clients, verify the native and
   server updates coexist with matching values. No duplicate lines for
   a name/quest/objective, no missing companion objective. Test a quest
   unsupported by server projection if convenient: native Questie should
   remain functional. Check Pally sees Shooter and Alt; Shooter sees
   Pally and Alt. Each player's local progress remains native.
5. Log Alt out and resummon; verify clean removal/restoration. Have Pally
   leave and rejoin the party, or form a new party, and verify no stale
   entries, prompt state for new members, and no cross-party leakage.
6. Repeat QFA.0 PING/PONG and relevant QFA.2 multi-objective regression.
   The automated test also covers an unmanaged headless member, module
   disable, core addon-channel disable, and rejection of malformed/non-
   party requests. Native client UI and actual wire timing still require
   Bloodworks validation.

## QFA.4 native authoritative catalogue and conditions

QFA.4 extends the common, immutable server-native value state before adding
AWQ catalogue transport. It does **not** extend the standard Questie
projection, change the accepted QFA.3 request path, send new AWQ messages,
calculate a Questie-compatible percentage, or accept/abandon quests.
The original technical design stages native state (QFA.4), then read-only
AWQP transport (QFA.5); this preserves that independently testable boundary.

Every occupied quest slot is retained, including unsupported or unknown
templates, incomplete/complete/failed quests, repeatables and quests with
no tracked conditions. The active status row supplies the native lifecycle
independently of any calculated satisfaction. An occupied slot with no row
has unknown native lifecycle, even if `GetQuestStatus` has historical
reward information. The accepted legacy projection continues to use its
existing `GetQuestStatus`, quest slot counters and actual item counters.
Both are preserved in the common value model; do not substitute one for
the other or use native slot index as Questie's objective index. Until
AWQP transport consumes full captures, standard compatibility polling
explicitly skips additional metadata and native condition reads. The
`nativeCaptured` marker prevents that compatibility-only value from
being mistaken for a known empty native condition list.

Native condition keys use the condition kind and original source slot
(zero-based); targets are entity IDs where applicable. Conditions are
not necessarily Questie regular objectives. Collected values:

| Condition | Data source |
|---|---|
| Creature, gameobject, talk/cast credit | Active status `CreatureOrGOCount`, signed template identity, flag evidence; original quest-slot counter retained separately for standard Questie |
| Item | Active status `ItemCount`, template ID and required count |
| Exploration/event | Template exploration/event flag; `Explored` as 0 or 1, not a guessed creature/location ID |
| Player kills | `PlayerCount` and template required count, with native special flag |
| Reputation | Both faction slots, signed thresholds and actual signed standing; missing DBC faction or recorded state is unknown, not fabricated zero |
| Required money | Absolute required copper and `HasEnoughMoney`; actual wallet never retained or printed |
| Timer | Template configured seconds converted to ms, status `Timer` remaining ms, raw slot deadline/sentinel separately; running condition only if active status incomplete |
| No conditions | Explicit empty array, active lifecycle still separate |

Malformed/flag-inconsistent counted rows retain raw counters but do not
claim satisfaction. Event and timed values are unknown without the active
row, not zero. Raw reputation can be negative and valid; no ratio is
implied by signed thresholds. A reward amount is not a required-money
condition. A timer is not an accumulating quest objective. Readiness is
core active `COMPLETE`, not a calculation of condition satisfaction or
proof every reward/turn-in eligibility predicate will pass. No mutating
eligibility, SQL, inventory modifications, or quest calls are used.
The second reputation threshold is collected as declared even though the
pinned core's `CanCompleteQuest` directly checks the first threshold only;
separate reputation-change/eligibility paths exist. Neither rep condition
or timer is used to manufacture a lifecycle. `GetQuestSlotTime` is raw
core time (including failure sentinel 1); use status Timer for remaining
ms and separate actual lifecycle to interpret it.

`CollectCatalogue` returns the ready viewer's own log even when solo,
followed by all current ordinary-party roster members. A ready peer with
no active quests is distinguishable from an unavailable peer: the latter
retains roster identity only, with absent log state. No stale progress or
unknown holder removal reason is inferred. Raids/BG/BF remain out of scope
for peer collection. Observed abandon/turn-in and reaccept naturally
produce fresh actual active log state; persistent acceptance tokens and
removal reason classification are deferred to the versioned protocol
stage (a poll alone cannot distinguish an identical reaccept between ticks).
Metadata collection includes numeric zone/sort, level, flags/method and
repeatable/seasonal; localized names/descriptions and Questie-equivalent
normalization belong to QFA.5. No Questie DB is needed for native state.

No configuration changes. Startup:

```text
AWQuestieForAll QFA.4 v1.0 initialised - native quest catalogue and conditions
```

Two GM-only diagnostics, enabled by the existing master switch, use the
world-thread inspection queue. They revalidate live readiness and party
membership at execution and never send a synthetic or actual addon packet
or change a publication cache. The existing `.awqp inspect` still tests
standard Questie projection only.

- `.awqp catalogue` — list active IDs for self and every current ordinary
  party member (including peer-only quests); mark unavailable roster
  members explicitly rather than pretending their logs are empty.
- `.awqp state QUEST_ID` — clear your target for self, or select a ready
  human/bot party member. Prints native lifecycle, template/status-row
  availability, metadata, condition kind/slot/target, actual, required and
  condition satisfaction. No target outside current party is allowed.
  A missing quest is reported as not in the active log, not rewarded.

### Bloodworks QFA.4 acceptance

1. Use Shooter, Pally, and Alt as before. Run `.awqp catalogue` and compare
   the IDs for each character with their actual quest logs. Leave a quest
   only on Alt and verify the catalogue retains it. Test solo Shooter or
   Pally if convenient; the catalogue should still include the own log.
2. Use Elwynn Forest quest 62, The Fargodeep Mine, an exploration/event
   quest. Accept on one or more characters but do not enter the mine yet.
   Select each and run `.awqp state 62`. Expect `exploration/event`,
   `actual=0 required=1 satisfied=no`, lifecycle `incomplete`, and no
   fabricated mob/item. Enter/explore the mine on one character and run
   again; expect actual=1 and lifecycle complete if the core awards
   completion. Compare independent states if party credit is awarded to
   more than one player; use real observed quest status, not assumed credit.
3. Inspect a delivery-only/no-objective quest if available, e.g. previously
   tested Rest and Relaxation (2158) if not already turned in. Expect zero
   conditions with actual lifecycle (may be complete immediately). Complete
   or abandon one quest and check `.awqp catalogue` no longer lists it for
   that source while other holders remain. The state command should report
   not in active log, not claim a reward.
4. Inspect Protect the Frontier (52) with differing Prowler/bear progress,
   and Kobold Candles (60) if available. Native counts should match actual
   log; legacy `.awqp inspect` and tooltips must continue to work. No
   exploration tooltip is newly added by QFA.4.
5. Log Alt out and run `.awqp catalogue`; if still on the party roster,
   Alt should be unavailable, otherwise absent. Resummon; current active
   state returns. Select a character outside the party and verify the new
   state command refuses access. Test self state after clearing target.
6. PvP, reputation, money, failure/timer, mixed and repeatable reaccept
   are covered by simulated native-state tests; live validation of these
   less convenient quests may be deferred to quarterly acceptance. Do not
   use a GM quest mutation to manufacture a genuine completion test.

The QFA.4 adapter deliberately creates mismatching status/slot counters,
unknown status/template/faction cases, signed standing, zero and missing
timers, failed and reaccepted quests, malformed count flags, unavailable
roster entries and own-only logs. Existing QFA.0--3 suites still run,
including Questie's real callback and 30,000 legacy compatibility cases.
Native compilation and client observations remain required on Bloodworks.

## QFA.5a — read-only AWQP catalogue transport

This increment enables the opt-in server-owned catalogue, independent of
standard Questie and the GM probe. It is not the production QuestieLog addon.
QFA.5b adds richer/localised metadata and remaining logical fields
(instance/revision and explicit lifecycle reason). Completion percentage
calculation belongs to the client, not the server. Until then a removed holder is only known to be absent, not
necessarily rewarded or abandoned. No quest operations are implemented.

### Development setup

Enable `AWQuestieForAll.Enabled = 1` and
`AWQuestieForAll.Protocol.AlexieWoW = 1` in the actual Bloodworks module/world
configuration. Keep `AutoSync` as previously configured. DevelopmentProbe
can be off. Build and restart. Copy the entire
`tests/addon/AWQuestieProbe` directory to the 3.3.5a client's
`Interface/AddOns/` folder, enable AWQuestieProbe, then log in or reload.
No Questie dependency, GM permission or SavedVariables.

- Expect `AWQ: F baseline 1: ... members, ... holdings`.
- `/awq quest 62`: named character states and native conditions.
- `/awq dump`: raw authoritative records, including own and party-only quests.
- `/awq resync`: request a new full view, without altering quests.
- Compare against the GM `.awqp catalogue` and `.awqp state 62`.
- Complete or abandon a quest on one character: expect a delta and only
  that character's holding changed/removed. Have a party member retain it.
- Log Alt out and re-summon; expect a new full view on scope changes.
- Reload the diagnostic addon on one human: other humans' view unaffected.
- Disable Questie on a client and repeat; the diagnostic addon still works.
- Test a solo non-GM character; only the character's own log is available.
- Disable the AWQP config and restart/relog (or reload configuration if
  available); diagnostic view must not continue to assert authoritative data.

### Wire contract (development v1)

ASCII `AWQ<TAB>1<TAB>TYPE<TAB>...`, entire wire <=240 bytes.
Only authenticated self-whisper HELLO/RESYNC with a bounded nonce is accepted;
other client AWQ messages are consumed. WELCOME echoes nonce and establishes
a new decimal stream epoch; BEGIN carries epoch, seq, F/D, chunk count;
CHUNK carries epoch, seq, one-based index and up to 160 opaque payload bytes;
END carries epoch, seq and count. No partial application, rejects missing,
duplicate or out-of-order chunks. HEARTBEAT carries epoch and committed seq.
DISABLED and ERROR invalidate view. Unknown/unavailable data is not zero.

Payload is a set of `key=value|` records. Empty value is a delta deletion.
`M<guid>` = hex UTF-8 name, readiness bit, H/B/?.
`Q<guid>:<questId>` = lifecycle ordinal, log slot, zone/sort, level, flags,
template-known bit, status-row-known bit, hex base title; then zero or more
semicolon-separated native conditions (kind ordinal, native slot, entity ID,
required, actual or ?, satisfied 0/1/?). Enum ordinals are those in
AWQuestieState.h. Money never includes actual wallet. GUIDs are decimal
strings, not Lua numbers. No operation requests or percentages in this gate.

Streams are opt-in; at most 256 streams and 256 coalesced pending requests,
one forced reset per two polls, <=512 chunks per transaction, <=32 data frames
per recipient/poll, <=256 frames per poll with round-robin scheduling.
Oversize fails closed; no partial transaction. Scope/availability changes
invalidate queued frames and start a fresh full baseline. Login/reset and
disconnect clear the old stream. The client invalidates incomplete/gapped
data and retries a bounded number of times; heartbeat loss expires authority.
An ordinary party is limited to five members and 125 quest holdings.
Collection remains per subscribed viewer for this gate; optimise shared
collection and metadata caching before release load testing.

### Tests

```sh
LUA=texlua bash tests/check-wire.sh /path/to/Questie-335
bash tests/check-adapter.sh
bash tests/check-probe.sh
texlua tests/awqp-receive.lua "$PWD"
```

The adapter and Lua tests simulate transport and core APIs. A native build
and WoW client acceptance remain required, particularly for message pacing
and the self-whisper receiver under live traffic.

### Separate quarterly work packages (not QFA.5a)

- Party-aware bot quest retention: retain obsolete quests held by party
  members, permit eligible party-offered quests, preserve normal cleanup
  for unrelated quests, and correct stale status after abandonment.
- Autonomous bot exploration credit: process native quest-related trigger
  events based on a headless bot's own position/movement, independent of
  its controller, for controlled and random bots. Investigate pinned hooks
  and APIs first; no AzerothCore or mod-playerbots patches.


## QFA.5b — enriched read-only AWQP v2

The existing AWQ v1 catalogue and GM PING/PONG remain available. The new
diagnostic addon negotiates v2 using the same self-whisper prefix and framing
but version 2 in the envelope. No additional config keys. Neither protocol
accepts a quest-management request yet.

- v2 M rows append class ID (or ?) and a capability mask (0: no remote
  operations implemented). Bot role is not ownership or authority.
- v2 Q rows prefix decimal instance token and revision. Both are scoped to
  the recipient's stream epoch. Revision changes when the observed holding
  changes; a native acceptance or observed removal/reappearance replaces
  the token. The native accept/reward/abandon hooks are observations, not
  required for detecting a missing slot. Some Playerbots and GM paths bypass
  them; no claim of detecting an unobserved direct remove-and-readd between
  polls. Before QFA.7, mutation authorization must revalidate the actual
  instance and live target, not rely on this diagnostic field alone.
- v2 Q conditions append R (native regular objective candidate), S (special
  condition, e.g. money/timer), or ? (unverified leaderboard membership).
  Native counted kill/object/item conditions with valid flags are candidates;
  explore/event, PvP, reputation and malformed conditions are deliberately
  unknown in this classification. Questie client corrections and client
  leaderboard visibility may differ. No percentage is computed on server.
- R records have the same subject/quest key as Q except for the leading R,
  and contain old token, old revision and reason (0 unknown, 1 rewarded,
  2 abandoned). A reward hook means actual hand-in, not merely readiness.
  Record lasts one transaction, then is removed. If a stream resets because
  of membership/readiness or a missed event queue, the whole old epoch is
  invalidated rather than guessing removal reasons. No historical ledger.
- Metadata request: AWQ TAB 2 TAB META TAB nonce TAB questId. Only ready
  holdings in the requesting viewer's current catalogue authorize a lookup.
  One selected metadata record per stream, removed when another is selected,
  the holding disappears, or the stream is reset. Unauthorised/missing data
  returns META_DENIED with epoch and quest ID; no arbitrary DB lookup output.
- T<questId> record: recipient DB locale, native quest type, method, repeatable,
  seasonal, hex title, objectives, details, area description, completion text,
  offer-reward text; semicolon-separated labels (condition kind, native slot,
  target, hex text). Locale falls back to base text if the translation is
  missing. Creature/gameobject objective text takes precedence over entity
  name; item labels use item templates. Event uses area description then
  objectives. Other conditions may have no exact label. Empty is an empty
  field; ? means an over-limit string was omitted without breaking UTF-8.
  Title limit 256 bytes, objectives 1024, details 2048, other quest texts 512,
  labels 160. The record uses bounded existing chunks: no partial metadata.
  Actual reward items/XP and computed Questie-specific labels/percentages
  are not part of this increment. Localised text is scoped to the recipient,
  not to the language of the quest holder. Metadata is not resent on a
  normal counter delta when unchanged.

Lifecycle observations are held in a bounded 1024-event queue between world
polls, and never retain an entity pointer. The current origin/transport,
recipient scope and sequence checks still apply. The old v1 client may
continue to use v1 but will not see the extra fields.

### QFA.5b acceptance

1. Apply after QFA.5a; run all three existing regression scripts. Build/install
   on Bloodworks with AWQP enabled, no additional configuration.
2. Replace Interface/AddOns/AWQuestieProbe with the v2 directory (or zip).
   Reload both clients. Expect full baseline, then /awq quest 52 to show
   instance/revision and objective classifications.
3. /awq meta 52; wait for "Metadata ready", then /awq show 52. Check title,
   description and Prowler/Young Forest Bear labels. Repeat for 60 and 62,
   including a party-only quest. The old selected metadata is removed.
4. /awq meta 99999999 returns Metadata unavailable; no unrelated quest data.
5. Kill a required creature: same instance, increased revision, real counters.
   Hand in one character's quest: rewarded reason when the native hook fires;
   inspect the others, whose holdings remain. Abandon and reacquire an ordinary
   quest: abandoned reason, then different instance within the same epoch.
   A direct bot/GM removal that bypasses hooks may report unknown.
6. Logout/rejoin Alt: new full epoch, no stale data or old instance identity.
   /reload, /awq resync and a client without Questie continue to work.
7. Optional: use a client with another supported locale. Verify translation
   where DB locale entries exist, otherwise base fallback. Automated tests
   simulate this; one enUS client cannot verify real translated data.

Management permissions and actual quest operations are deferred to QFA.6/7.
Completion parity is a QuestieLog client requirement at QFA.8; the remaining
unverified remote leaderboard classifications must be addressed there rather
than silently presenting a misleading percentage.

## QFA.6 — native shared-quest acceptance

The module can accept an ordinary genuine quest share on an eligible
Playerbot after native core/Playerbots processing. This works with the
standard client quest log and does not require Questie or QuestieLog.

```ini
AWQuestieForAll.BotsAutoAcceptQuests = strategy
AWQuestieForAll.AllowQuestSharePolicyOverride = 1
```

- `no`: do not automatically accept through this module.
- `strategy` (default): respect either the receiving bot's `quest` or
  `accept all quests` non-combat strategy.
- `all`: accept eligible shares irrespective of those strategies.
- An authenticated AWQP v2 client may request its own session preference
  (`default`, `no`, `strategy`, `all`) when overrides are allowed. Only
  verified manager ownership of a receiving bot makes that preference
  effective. Party leadership, the sharer's preference, and an AI's
  current leader do not establish ownership. No verified controller means
  realm default. A preference is cleared at character login/logout.
- This policy controls the module only. It neither prevents native
  auto-accept nor changes Playerbots strategies. No upstream patches.
  Without Playerbots headers the acceptance path is disabled; the
  catalogue and standard Questie path still function.

The module correlates an incoming native share request, a matching
server-to-sharer sharing result, and the actual native quest-details
packet sent to the receiving headless session. This distinguishes a
genuine share from a spell-started quest or ordinary quest dialogue.
A bounded queue allows native handling 500 ms of grace; offers expire
after five seconds, and competing dialogues or logout invalidate them.
The world poll checks readiness, the live divider, party/map scope,
actual bot identity, controller policy, active sharer holding,
shareability, interaction, eligibility and capacity. It calls the native
accept handler only once and verifies that the quest is really in the
recipient's active log. QFA.6 v1.1 also invokes the native
`HandleQuestPushResult` decline path for a verified, unconsumed bot
offer denied by policy or rejected by the pre-acceptance validation
checks. This sends the ordinary decline response to the sharer and lets
the core clear the divider. No direct quest or divider mutation. Native
acceptance, expired or superseded offers, humans, unavailable bots,
and changed or unverified party scope are not declined. The module
does not retry an attempted native acceptance, even if it fails.
Realm policy no (including with overrides disabled) declines valid
unconsumed offers; a disabled module or invalid configuration remains
inert. Every successful module acceptance is logged; other processed
outcomes are logged with DevelopmentProbe=1. The log field decline is
cleared, not-cleared, or not-attempted. A not-cleared outcome is not
retried or force-cleared.

AWQP v2: self-whisper `AWQ TAB 2 TAB POLICY TAB nonce TAB mode` after
HELLO. The reply is `AWQ TAB 2 TAB POLICY TAB epoch TAB mode TAB status`
(status ok, disabled, or capacity). There is no bot or quest ID in this
request and the reply acknowledges storage of the session preference,
not authority over a particular bot. The diagnostic addon provides
`/awq policy default|no|strategy|all`. The probe does not persist the
preference; future QuestieLog will save and reapply it.

### QFA.6 acceptance

1. Apply QFA.6 v1.0 after QFA.5b, then the incremental v1.1 patch.
   Run check-wire.sh, check-adapter.sh and
   check-probe.sh (the last also runs check-share.sh). Build on
   Bloodworks. Set the two configuration properties above, and enable
   DevelopmentProbe for outcome diagnostics. Check QFA.6 startup
   for a valid policy and available Playerbots API.
2. Use two humans and one eligible bot with room in its log. Arrange
   one human as the bot controller and the other as party leader.
   Use an ordinary sharable quest (not native auto-accept) held by
   the non-controller but not the bot. Disable both relevant NC
   strategies on the bot. With default strategy policy and no override,
   share from the non-controller: policy-denied, no module acceptance.
3. Install the updated AWQuestieProbe on both clients. After full baseline,
   request all on the non-controller and wait for the acknowledgement.
   Repeat the share: still denied for this bot. Request all on the
   controller and repeat: accepted; verify actual active log and AWQP
   holding. With v1.1, the first two attempts should send a native
   decline response and log result=policy-denied decline=cleared.
   Repeat A/B/C without logging out the bot or manually clearing its
   divider. Rejected offers from before the upgrade may require one
   logout/resummon to reset. Do not treat a busy response or absent
   sharing packet as a policy test.
4. On another ordinary offer, restore controller preference to default,
   enable accept all quests on the bot, and share from the non-controller:
   strategy permits the pending offer. Set controller preference to no
   for another non-controller offer: module denies even with that strategy.
   A native acceptance by Playerbots (e.g. from its master) may still
   occur under no, and must not be duplicated by this module. A
   genuine offer still pending at the grace poll is declined instead
   of left busy.
5. Verify a normal human recipient is never auto-accepted by the module,
   and ordinary Questie/AWQP progress still updates. The automated suite
   exercises capacity, eligibility, stale/competing offers, scope, bounds,
   configuration and disabled overrides. Live validation of those
   negative cases and ClassBot-specific ownership is still desirable.

Remote quest abandonment and the separate Playerbots obsolete-quest
cleanup/exploration improvements are not included in this increment.

## QFA.7 — authorised remote quest abandonment

```ini
AWQuestieForAll.AllowBotQuestAbandon = controlled
```

Requires the module, AWQP and the core addon channel to be enabled.
No additional Questie dependency. The server policy is no (deny all),
controlled (only the requester's verified Playerbots-manager-owned party
bots; default), or all (any verified Playerbot in the current ordinary
party). Invalid configuration denies all. Humans, including selfbots
with real game sessions, are excluded regardless of GM rank or leadership.
Unavailable or unverified headless sessions are excluded. Neither
physical proximity nor the sharer's control of a quest is required:
remote management follows the live ordinary-party roster, including
different maps. Raid, BG/BF and unrelated characters are out of scope.
No client-side overrides of abandonment policy.

The QFA.6 manager authentication helper is now shared by both features.
Without the Playerbots API, AWQP remains usable read-only. The server
advertises capability bit 1 only for ready authorised bots. Old v1 and
v2 catalogue clients remain unchanged (zero capability mask). The new v2
client opts in with `AWQ TAB 2 TAB HELLO TAB nonce TAB ABANDON`; RESYNC
preserves the negotiation. A client without this negotiation cannot
perform abandonment. No changes to the native Questie protocol.

### Protocol and validation

The request is `AWQ TAB 2 TAB ABANDON TAB nonce TAB epoch TAB operationId
TAB questId TAB targets`, where targets is a comma-separated list of
`guid:instance:revision` (one to four unique explicit targets).
Numbers are canonical positive decimal, with GUIDs, tokens and epochs
kept as strings in Lua. No implicit server-side target selector and no
client-supplied native slot. Length is at most 240 bytes including AWQ
prefix. Ingress is the existing authenticated self-whisper; read-only
requests cannot displace a pending operation. One pending operation per
requester, bounded existing inbox and per-poll budget, expiry 15 seconds.
Operation IDs increase per epoch; consume once, including denied batches,
and never retry automatically. The request is rejected during an
unfinished baseline/transaction or after the stream epoch changes.

At execution revalidate ready requester, ordinary party identity,
membership, same live group, headless verified bot identity, policy and
control, scope, exact last published instance and revision, and match
the freshly collected live row (other than the continuously ticking
timer). Login/logout observations invalidate the affected roster epoch.
Observed quest acceptance/reward/abandonment and overflow invalidate stale
identities. Native slot is found uniquely in the live quest log, with a
known template and active incomplete/complete/failed status row.

The module invokes the pinned core's `HandleQuestLogRemoveQuest` on
the bot session, preserving source-item/unequip restrictions, inventory
cleanup, timed quest cleanup, PvP state, achievements, persistence and
native hooks. Success requires both active slot and native status row to
be absent afterward. Do not call partial Player::AbandonQuest or write
slots/database rows directly. A native rejection is not retried.
The native abandonment event is distributed immediately to all viewer
streams, including other requests in the same world poll.

Per-target reply: `AWQ TAB 2 TAB OP_RESULT TAB epoch TAB operationId TAB
questId TAB targetGuid TAB status`. Examples: abandoned, not-controlled,
policy-denied, human-target, not-party, stale-instance, stale-epoch,
stale-scope, native-rejected, replay, busy, expired. Batch operations
are independent, not atomic; one failure does not prevent other
legitimate targets. A reply is not a quest update: the client waits for
the authoritative catalogue removal (reason abandoned). The server
does not infer a success from the client request or native void return.

As in QFA.5b, direct Playerbots/GM paths can bypass lifecycle hooks;
a completely identical direct removal and re-add between world polls
with no observation cannot be distinguished without an upstream
generation counter/hook. All observable events/changes and stale
published rows are denied; this residual limitation is not claimed
solved. No upstream patches are introduced.

### QFA.7 acceptance

1. Apply after accepted QFA.6 v1.1; run all three standard checks.
   Set AllowBotQuestAbandon=controlled on Bloodworks and confirm QFA.7
   startup shows Playerbots API=true and AWQP=true. Rebuild/restart.
2. Install the updated AWQuestieProbe on both clients. Use the existing
   Shooter/Pally/Alt party. /awq quest 47 on both. Pally should see
   abandon=yes for Alt, Shooter should see abandon=no. Humans show no.
3. Shooter: /awq abandon 47 Alt confirm. Expect not-controlled; Alt's
   holding remains. Pally: /awq abandon 47 Shooter confirm. Expect
   human-target; Shooter's holding remains. Explicit character syntax
   deliberately sends a request even when advertised permission is no,
   to test server authorization. The all selector sends only eligible
   holders from the current catalogue; the server still validates each.
4. Pally: /awq abandon 47 Alt confirm. Expect abandoned and exact
   authoritative removal from both clients. Shooter/Pally's holdings
   are unchanged. /awq quest 47 and native bot quests all verify.
   Share the quest again and verify a new instance token.
5. Repeat on an eligible bot quest with quest-bonded/source items and
   (if available) a timed quest. Check the native item and timer
   effects. Simulations verify handler dispatch and modeled cleanup,
   not the actual inventory implementation.
6. With server policy no, repeat an explicit Pally attempt on a bot
   holding; expect policy-denied. With all, Shooter may abandon Alt's
   active quest even though Pally controls Alt, but never a human's.
   Restore controlled after testing. Config changes may reset epochs;
   wait for a new full baseline before every operation.
7. Optional multi-bot party: /awq abandon <questID> all confirm on an
   agreed test quest, or use explicit character requests individually.
   Confirm only the eligible targeted bots lose the holding. Automated
   tests additionally exercise stale identity, replay, native rejection,
   scope changes, invalid policy, mixed batches and concurrent requesters.

## QFA.9a — shared static quest metadata cache

AWQP v2 selected metadata now uses a single world-thread, lazy, in-memory
cache across viewers. No client, wire format, permission, or configuration
changes are required. The legacy Questie projection and AWQP v1 remain
unchanged. The cache is keyed by quest ID, requesting locale and wire-format
version; static objective identities are compared before reuse. A record is
built from ObjectMgr quest/entity definitions and localised text (base fallback)
only on a miss. Keep raw quest substitution tokens. Never store player
progress, quest ownership, session pointers, or permission decisions in it.
A live eligible holding and an extant quest template are still required
before metadata can be returned, including for a warm record.

The initial limits are 2048 definitions and 8 MiB of serialized row plus
schema bytes (not total allocator overhead). Evict least-recently-used entries
as needed; oversize records and missing definitions are not retained.
Absolute 60-second expiry on access is independent of hits and is a conservative
fallback for native quest/entity/locale data reloads: the module does not assume
that every reload exposes an invalidation hook. Configuration reload signals an
immediate cache clear on the next world poll; restart clears all state. Existing
v2 clients may retain previously fetched text until their own resync or new
metadata delivery. Explicit metadata generations and batch transport are
deferred to QFA.9b. No new requests, throttling or transfer limits are introduced.

GM-only `.awqp cache` reports entries, payload bytes, cumulative hits/misses,
LRU evictions, accessed expirations and invalidations on the world poll.
Counters survive cache clear but reset at worldserver restart. They measure
server lookups, not requests on the network (the existing selected metadata row
is evaluated each poll). Cache capacity and expiry are implementation defaults;
revisit only if measurements show a need.

### QFA.9a acceptance

- Run the standard adapter, probe and wire checks. The adapter check now
  exercises bounded LRU, absolute expiry, clear, schema changes, missing
  definitions, locale/format separation, reuse across viewers, and unchanged
  AWQP v1/v2 scope and live counters.
- Build/restart on Bloodworks; confirm the QFA.9a startup line.
- With AWQuestieProbe or QuestieLog, retrieve metadata for a current party
  holding. Repeat for another same-locale viewer; `.awqp cache` should show
  hits and not create another entry for the same definition.
- Change live objective progress; the existing catalogue updates normally.
  A warm definition must not authorise an unrelated or withdrawn quest.
- Reload worldserver configuration and check invalidations increase.
  Existing selected metadata can repopulate immediately on the same poll.
  A full restart should start cold.
- QFA.9a does not yet eliminate the v2 client single-quest request pacing.

## QFA.9b — AWQP v3 batch metadata transport (backend + probe)

QFA.9a's cache is now controlled by `AWQuestieForAll.CacheSize` (1000
quest/locale/format entries by default, 0 disables caching) and
`AWQuestieForAll.CacheExpire` (3600 seconds from construction by default,
0 disables time expiry). Negative values revert to defaults. The initial
fixed payload-byte limit has been removed; LRU capacity is the configured
entry count. Reload config clears/reconfigures the cache; GM
`.awqp cache clear` clears it. `.awqp cache` includes effective settings,
metadata generation and batch request/record/message/byte counters.

v1 and v2 clients keep their existing wire formats and requests. v3 opts
in via `AWQ TAB 3 TAB HELLO TAB nonce [TAB ABANDON]`. The v3 WELCOME adds
a positive process-local metadata generation after its epoch. A cache clear
or config reload increments generation and resets v3 streams to a new epoch.
Clients also treat a different realm/session as a different cache context.
Ordinary catalogue frames retain v2 row schemas, including stable holding
identity and lifecycle; management negotiation retains existing semantics.

Read-only batch request (fields separated by TAB):
`AWQ 3 META_BATCH nonce epoch requestId PARTY_ONLY` or
`AWQ 3 META_BATCH nonce epoch requestId IDS id,id,...`.
PARTY_ONLY derives all unique ready party holdings not held by the viewer;
IDS deduplicates explicit IDs and returns denial for out-of-scope IDs.
Request ID is a monotonically increasing positive decimal within the epoch,
independent of mutation operation IDs. One outstanding logical request per
viewer; a client waits for the result or times out before retrying missing
IDs. Explicit lists must fit the native 240-byte full message; a full
PARTY_ONLY request can cover the complete party without enumerating IDs.
The request runs on the next normal world poll, without the sequential
metadata pacing of v2.

All response frames begin with `AWQ 3`, then:
- `META_BEGIN epoch requestId generation recordCount`
- `META_ROW epoch requestId questId status chunkCount` (ok, denied, unavailable)
- `META_CHUNK epoch requestId questId chunkIndex payload`
- `META_END epoch requestId questId chunkCount`
- `META_DONE epoch requestId recordCount`
- `META_ERROR epoch requestId stale` for a replay/stale ID.

A successful row uses the existing v2 metadata field schema, raw localised
text and existing per-field limits; the template definition payload is split
into 160-byte opaque chunks and validated before publication. Unknown or
denied rows have zero chunks. No total catalogue-size throttle, per-record
delay or additional app-level bandwidth cap is imposed. Existing catalogue
transport bounds remain. Epoch/generation changes invalidate in-flight
requests; live scope is checked before response delivery. Metadata never
changes authoritative progress or grants access to arbitrary quests. Partial
or malformed batch records are discarded without discarding the catalogue
or already validated records. A complete batch can exceed the v2 one-
transaction byte limit: each definition has its own framing and validation.

This increment deliberately retains the v2 definition schema; expanded
reward/category metadata and improved text field limits are not implemented
here. AWQP progress continues without metadata being included in Q rows.
Probe starts in v2 mode for legacy compatibility; use `/awq v3` to opt in
and `/awq v2` to switch back. QuestieLog v3 integration is a later increment.
Do not enable AWQuestieProbe and QuestieLog simultaneously on one character.

### Acceptance
1. Build/test using the three standard check scripts. Restart Bloodworks,
   confirm the QFA.9b line. Install probe from tests/addon/AWQuestieProbe.
2. Disable QuestieLog temporarily; leave regular Questie enabled. /reload.
3. Join an ordinary party with differing quest logs. Run `/awq v3` then
   wait for baseline. `/awq batch party` and inspect `/awq show <questId>`.
   Repeat; `.awqp cache` should show a single additional batch request
   and hits for already cached definitions.
4. Use `/awq batch ids 62,76,999999` with actual held IDs substituted;
   expect valid definitions and an explicit denial for the unheld ID.
5. `.awqp cache clear` should invalidate v3 scope and rebuild on next
   request; check configuration reload reflects size and expiry overrides.
6. Verify v2 fallback via `/awq v2`, `/awq meta <heldQuestId>` and normal
   progress. In-game latency measurements remain an acceptance task.

### QFA.10 — explicit quest management (AWQP v3)

QuestieLog negotiates management with `AWQ\t3\tHELLO\t<nonce>\tMANAGE\t<ask|always|no>`.
Legacy v1/v2/v3 handshakes, catalogue and metadata batches remain unchanged.
For negotiated clients, the final member field is the abandonment status:
0 unknown, 1 eligible, 2 human, 3 not controlled, 4 server disabled,
5 unavailable. `S<guid>:<quest>=1` announces an eligible quest request
source in the committed catalogue; its deletion withdraws permission.
The client renews its human-sharing presence with
`PRESENCE <nonce> <epoch>` every 15 seconds; the server expires it after
45 seconds. Human sharing consent is a session setting, not a database grant.

- `AWQuestieForAll.AllowQuestRequestFromBots = controlled` (default),
  `none` denies bot requests, `all` permits verified live party bots.
  Invalid values deny requests. Existing `AllowBotQuestAbandon`
  remains independent.
- `REQUEST <nonce> <epoch> <operation> <quest> <guid:instance:revision>`
  identifies exactly one holder. The existing `ABANDON` operation accepts
  up to four explicitly selected eligible bot holdings. Neither grants
  permission to mutate a human holder's quest log.
- Human holders require a compatible active session. Their preference
  `ask` creates an authenticated `SHARE_OFFER <epoch> <ticket> <quest>
  <requesterGuid>` and a 30-second consent ticket; `SHARE_REPLY <nonce>
  <epoch> <ticket> <yes|no>` binds to that holder. `always` approves
  immediately; `no` denies. Replays, changed scope and stale holdings
  cannot authorize acceptance. Results are correlated by operation ID.
- On approval, native quest eligibility and acceptance are used for the
  exact requester and holder without broadcasting a push or setting a
  divider. The request must be a normal shareable active quest, on the
  same map, with available quest-log and inventory capacity; incompatible
  source-item quests, auto-complete/turn-in-only quests, pending binds and
  unrelated native share dividers are refused. Native quest acceptance
  side effects (including PARTY_ACCEPT quests) are unchanged. No automatic
  retry or optimistic catalogue edits occur.

The adapter test suite covers standalone and Playerbots builds, exact
instance authorization, policies, human consent, spoofing and replay
with simulated native acceptance. A real AzerothCore build and in-game
acceptance/abandonment test are required before merging this stage.

### QFA.11 — bounded party Synch

A QFA.11 client opts in with `AWQ\t3\tHELLO\t<nonce>\tMANAGE2\t<ask|always|no>`.
The WELCOME suffix `SYNCH` acknowledges that capability. Existing MANAGE
and legacy catalogue clients receive their previous record formats.

For this capability, `Y<guid>:<quest>=1` advertises an eligible outgoing
share to a live missing recipient, alongside the existing `S` request
sources. A Synch request is one packet:

```
AWQ\t3\tSYNCH\t<nonce>\t<epoch>\t<operation>\t<catalogue-sequence>\t<hex-mask>
```

The mask addresses lexically sorted S/Y edges in the committed snapshot,
low bit first in each hex digit. At most 200 edges require 50 hex digits.
The server rejects uncommitted or stale scope/sequence, invalid padding,
duplicate request sources for a quest, replay, and concurrent mutation.
Selected source instances are captured and checked again before mutation.
No arbitrary quest/target IDs or unselected recipients enter the batch.

Outgoing verified bots are subject to the existing effective
`BotsAutoAcceptQuests` strategy/all/no and controller override policy.
Incoming bot requests use `AllowQuestRequestFromBots`. Human recipients
(including non-addon clients) receive individual native share offers;
human sources use QFA.10 ask/always/no. Native human offers are issued
one at a time in a batch, waiting for a real response for at most 30
seconds; a timed-out native divider is never overwritten or cleared by
the module. A human may still accept that outstanding native offer later.
Unrelated busy dividers are refused. Native eligibility, quest capacity,
source-item restrictions and consent remain authoritative. PARTY_ACCEPT
quests are excluded from Synch because native acceptance can prompt
unselected party members; single-quest operations remain unchanged.

The world loop processes up to eight actions per recipient per poll,
under the existing global budget; each batch has a five-minute lifetime.
Results are `SYNCH_RESULT <epoch> <operation> <edge> <status>` (pending
or final), followed by `SYNCH_DONE <epoch> <operation> <status>`.
No optimistic progress edits, automatic mutation retries or upstream
patches. Scope change cancels remaining work; already accepted quests
are not rolled back. Expired/declined/busy outcomes are not reattempted.

QFA.11 tests cover actual serialized selections and exact results in
standalone and Playerbots simulations. Real AzerothCore compilation and
live bot/human tests remain required before merging.

### QFA.11b — Synch eligibility presentation

An optional v3 `HELLO nonce MANAGE3 ask|always|no` negotiates
`WELCOME ... SYNCH_STATUS`. All existing MANAGE2 clients keep their
positive-only Y rows and unchanged Synch selection masks. The extended
catalogue publishes a Y row for each missing holding of a viewer's
active quest in their current ordinary party. Value `1` remains the
only actionable share edge. Other values report `completed` (native
rewarded status), `prerequisite` (native previous-quest check failed),
`ineligible`, `unavailable`, `busy`, `capacity`, `not-shareable`,
`source-item-restricted`, `policy-denied`, `cannot-interact`, or
other existing scope refusals. A Q row denotes a quest already held.
Reasons are read-only observations for this specific relationship, not
a dump of rewarded history. They update via ordinary atomic deltas and
do not participate in the operation bitmask. Mutation still revalidates
native eligibility and policy immediately before the exact action.

### QFA.11d — Detailed Synch eligibility

Clients may negotiate `MANAGE4` / `SYNCH_DETAILS` to receive additional
read-only Y denial values: `class-restricted`, `race-restricted`,
`level-restricted`, and `different-map`. Native class, race and level
checks run with messages disabled after the normal eligibility failure.
MANAGE3 receives the original reason vocabulary, and older clients remain
unchanged. No changes to share acceptance or quest eligibility: the
existing native acceptance path requires both players to be on the same
map/instance, but does not impose a proximity limit for player quest givers.

### QFA.11f — Playerbot quest share feedback

`AWQuestieForAll.BotsAnnounceQuestShares = 1` (default) enables
Playerbots' native whisper API for final outcomes of shares actually
executed by the module: explicit Synch outgoing shares and QFA.6
genuine native offers handled after the grace period. Feedback names
the quest and reports acceptance only if an active slot was observed,
or a refusal reason on a failed attempt. It targets the actual human
sharer, not a different bot controller. No whispers during catalogue
inspection or for human recipients, stale/consumed native offers, or
quest requests where the human is the acceptor. Set to 0 for quiet
operation; wire results and native notifications are unaffected.

### QFA.11g — Targeted Share and abandonment feedback

Targeted client Share uses the existing exact Synch edge mask, with one
quest and only the selected eligible recipients. No broadcast is required.
`AWQuestieForAll.BotsAnnounceQuestAbandons = 1` (default) sends a real
Playerbots whisper to the requesting human after confirmed native quest
removal. Denials, failed removals and replays do not produce success
whispers. A v3 `OP_FEEDBACK` acknowledgement before the unchanged
`OP_RESULT` permits updated clients to suppress duplicate success text.
Older clients remain compatible.

### QFA.12 — Full party mesh

Opt-in `MANAGE5` / `SYNCH_MESH` extends the committed catalogue with
`X<recipientGUID>:<questID>` rows for missing holdings within the union
of active party quests. The value is `from-<sourceGUID>` for an exact
eligible existing holder, or a bounded refusal reason. Old Y/S
eligibility and targeted Share are unchanged. The new MESH operation
uses the same epoch/sequence-bound bitmask, ordered by X key (maximum
500 edges, 125 hex characters). Selection never substitutes another
source and never sends an unselected edge. Result keys are X rows.

A controlled/all bot source must satisfy requester policy; bot recipients
must satisfy the effective automatic acceptance policy. A third-party
human source must have enabled sharing, and Ask generates an exact
recipient consent ticket (MESH_OFFER, or the existing SHARE_OFFER for
the initiator). Human recipients other than the initiator receive a native
share offer and are never auto-accepted. The same native accept handler,
instance checks, scoped job bounds and no-retry behaviour apply.
Bot recipient feedback is sent to the human who initiated the mesh.
The native map/interaction restrictions remain unchanged in this stage.

### QFA.12a — Unattended Synch transfers first

The confirmed set of exact edges is unchanged, but execution gives
unattended transfers priority over human-source Ask consent, and
both priority over native human-recipient offers. Within each phase
the existing quest ordering is retained. A native-only human can
leave their share dialogue unanswered without delaying eligible
automatic bot acceptances or already-authorized personal requests.
A bot transfer that needs a human holder's consent still waits for
that consent. Human offers are still serialized, never auto-accepted,
and the existing timeout, scope and native-divider checks remain.
This is a server-only scheduling change; no new wire capability or
QuestieLog version is required.
