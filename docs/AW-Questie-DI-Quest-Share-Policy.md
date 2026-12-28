# Deep Questie Integration — bot quest-sharing policy

Accepted design refinement, 28 December 2026. This is a forward design
decision for the later automatic acceptance stage, not functionality
implemented by QFA.1.

## Server policy and controller preference

The configuration replacement for the earlier boolean automatic-accept
proposal is:

```ini
AWQuestieForAll.BotsAutoAcceptQuests = strategy
AWQuestieForAll.AllowQuestSharePolicyOverride = 1
```

- `no`: this module does not accept quest shares automatically.
- `strategy` (default): accept genuine offers from party members only
  when the receiving bot has either the `quest` or `accept all quests`
  non-combat strategy.
- `all`: accept genuine offers regardless of those strategies.
- The override switch controls whether QuestieLog preferences may override
  the realm default. A controller's preference applies to their own bots,
  not other players' bots. A non-controlling sharer does not set that policy.
- The effective policy follows server restrictions, then an authorised
  bot controller preference, then the realm default. An absent preference
  or a bot without a recognised controller uses the realm default.
- The addon preference will offer use server default, no, strategy and all.
  Persist it in SavedVariables and send it on login/change through the
  authoritative AlexieWoW quest protocol. Server-side preference is session
  scoped; no new database table.
- The preference applies to genuine shares from the normal quest log as
  well as QuestieLog. A one-off per-share override was discussed but is not
  required. Do not grant a sharer authority over another controller's policy.
- This policy governs only this module's enhancement. It does not suppress
  native core auto-accept or native Playerbots behaviour, nor modify the
  receiving bot's strategies. Players without QuestieLog use the server
  default. No upstream patches.

The implementation must revalidate live party membership, the genuine
pending offer, quest eligibility, inventory and quest log capacity before
accepting; never duplicate an acceptance performed by the core or
Playerbots. Diagnose an already-held quest separately from a pending offer.

## QFA.0 verified on Bloodworks

Module commit 9e80f37 (QFA.0). The native GM self-whisper AWQ PING/PONG
worked without QuestieLog.

With Pally (153), Alt (154), and Shooter (156), the following share
observations were captured. Shooter was party leader and Pally was Alt's
controller in the three-member comparison:

| Quest / flags | Sharer | Alt's relevant strategy | Pending divider | Held |
|---|---|---|---|---|
| 2158 / 0x80008 (native auto-accept) | Pally | Not required by core | true | true |
| 47 / 0x8 | Shooter | Neither | true | false |
| 60 / 0x8 | Pally | Neither | true | false |
| 47 / 0x8 | Shooter | accept all quests | true | false |
| 60 / 0x8 | Pally | accept all quests | false | true |

Native acceptance of 2158 before its DETAILS packet is explained by the
pinned core's auto-accept branch. For 47 and 60, the before/after bot log,
share responses and QFA.0 trace establish the controller-specific gap in
this tested Playerbots configuration. QFA.0 itself never accepted a quest.
ClassBot-specific observation and remaining negative live scenarios were
deferred; they are not claimed as tested.

## QFA.6 implementation

QFA.6 implements the policy above. See README.md for the native-offer
correlation, protocol request, safety boundaries and acceptance plan.
The preference acknowledgement means session storage only, not ownership
of or authority over any particular bot. The diagnostic addon deliberately
does not persist it; QuestieLog will do so.

QFA.6 v1.1 resolves genuine, unconsumed offers denied by policy or
pre-acceptance validation through the native quest-push decline handler,
which sends a normal decline notification and clears the divider. This
also applies to realm no with overrides disabled; native processing still
has precedence. Offers with uncertain identity or scope are left alone.
No direct divider mutation, no retry, and master-disable remains inert.
