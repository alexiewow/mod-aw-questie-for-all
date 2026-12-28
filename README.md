# AlexieWoW Questie and Playerbots integration

QP.4 automatically reports actual, supported creature and item quest
objectives of player-added bots to human members of their party. QP.2's manual GM
diagnostics remain available. The bridge uses the tested Questie-335
9.6.0-335 (comms version 5) protocol. It does not change quest progress,
issue SQL or require a client addon modification.

## Build and configuration

Keep the directory name `mod-aw-questie-playerbots` under the core's
`modules` directory. Use the static `--mod-set=all` Bloodworks development
build with Playerbots. Install and conform before starting the new
worldserver. The defaults in `conf/aw_questie_playerbots.conf.dist` are both
off:

```ini
AWQuestiePlayerbots.Enabled = 0
AWQuestiePlayerbots.AutoSync = 0
```

Enable both on Bloodworks only. For manual diagnostics, enable only the
master switch. The core addon channel and Playerbots must also be enabled.
The startup/config-reload message identifies QP.4, both effective
switches and whether the Playerbots API was available at compile time.
Automatic sync fails closed if the build cannot see PlayerbotMgr.h;
an explicit error is logged if AutoSync was configured in that build.
No changes to AzerothCore or Playerbots sources are required. The automatic
feature uses the Playerbots manager API and therefore requires a compatible
build with that module present.

## Automatic synchronisation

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

## QP.4 one-shot diagnosis

With a GM targeting a nearby headless party member, run `.awqp inspect 33`
(or `.awqp inspect 7` for Kobold Camp Cleanup). One world poll later, the command reports
recipient session and group membership, headless readiness, the number
of human Playerbots managers, bot ownership, actual quest status and
objective eligibility, including objective type, slot, entity ID and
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
source tooltip registrations, updates, loss and removal. The second compiles the module against small simulated core/
Playerbots interfaces (with and without the manager API) and exercises
party selection, real-counter reads, dispatch, cleanup and refresh.

These tests are not a full AzerothCore build, do not execute the real
map scheduler, and do not verify network delivery or rendering in WoW.
