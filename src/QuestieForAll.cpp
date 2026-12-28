#include "AWQuestieWire.h"
#include "AWQuestieRequest.h"
#include "AWQuestieSync.h"
#include "AWQuestieState.h"
#include "AWQuestieLegacyProjection.h"
#include "AWQuestieMultiProjection.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "Config.h"
#include "DBCStores.h"
#include "ReputationMgr.h"
#include "Group.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerScript.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include <mutex>
#include <set>
#include <vector>
#if __has_include("CommandScript.h")
#include "CommandScript.h"
#endif
#if __has_include("WorldScript.h")
#include "WorldScript.h"
#endif

namespace
{
    using namespace Acore::ChatCommands;
    using AWQuestie::Message;
    using AWQuestie::ObjectiveType;

    bool Enabled()
    {
        return sConfigMgr->GetOption<bool>("AWQuestieForAll.Enabled", false);
    }

    bool AutoEnabled()
    {
        return Enabled() && sConfigMgr->GetOption<bool>("AWQuestieForAll.AutoSync", false);
    }

    bool InLog(Player* player, uint32 id)
    {
        for (uint8 i = 0; i < MAX_QUEST_LOG_SIZE; ++i)
            if (player->GetQuestSlotQuestId(i) == id)
                return true;
        return false;
    }

    // Only consider a single positive NPC entry in the first objective slot.
    // Choose an ordinary kill quest for the test. Scripted credit may differ.
    bool SingleCreature(Quest const* quest)
    {
        if (!quest || quest->RequiredNpcOrGo[0] <= 0 || !quest->RequiredNpcOrGoCount[0])
            return false;
        for (uint8 i = 1; i < QUEST_OBJECTIVES_COUNT; ++i)
            if (quest->RequiredNpcOrGo[i])
                return false;
        for (uint8 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
            if (quest->RequiredItemId[i])
                return false;
        return true;
    }

    Quest const* CandidateTemplate(uint32 id)
    {
        Quest const* quest = id ? sObjectMgr->GetQuestTemplate(id) : nullptr;
        return SingleCreature(quest) ? quest : nullptr;
    }

    Quest const* Candidate(Player* bot, uint32 id)
    {
        return InLog(bot, id) ? CandidateTemplate(id) : nullptr;
    }

    using Sync = AWQuestie::SyncState<ObjectGuid, AWQuestie::ObjectiveVector>;

    bool Ready(Player* player)
    {
        return player && player->GetSession() && player->GetSession()->GetPlayer() == player && player->IsInWorld() &&
            !player->GetSession()->PlayerLoading() && !player->GetSession()->PlayerLogout();
    }

    bool Human(Player* player)
    {
        return Ready(player) && !player->GetSession()->IsHeadless();
    }

    using PartyState = std::vector<AWQuestie::CharacterState<ObjectGuid>>;

    AWQuestie::QuestLifecycle Lifecycle(QuestStatus status)
    {
        switch (status)
        {
            case QUEST_STATUS_NONE: return AWQuestie::QuestLifecycle::Unknown;
            case QUEST_STATUS_INCOMPLETE: return AWQuestie::QuestLifecycle::Incomplete;
            case QUEST_STATUS_COMPLETE: return AWQuestie::QuestLifecycle::Complete;
            case QUEST_STATUS_FAILED: return AWQuestie::QuestLifecycle::Failed;
            default: return AWQuestie::QuestLifecycle::Other;
        }
    }

    // Construct truthful native conditions from the active status row.
    // Do not call CanCompleteQuest/CanTakeQuest: these are eligibility paths,
    // not a read-only progress API. No percentage is inferred from these rows.
    using AWQuestie::ConditionKind;
    using AWQuestie::NativeCondition;

    NativeCondition CountCondition(ConditionKind kind, uint8 slot, uint32 target,
        std::int64_t required, std::optional<std::int64_t> actual, bool valid)
    {
        std::optional<bool> satisfied;
        if (valid && actual)
            satisfied = *actual >= required;
        return {kind, slot, target, required, actual, satisfied};
    }

    void CollectConditions(Player* player, Quest const& quest,
        QuestStatusData const* progress, AWQuestie::QuestState& entry)
    {
        // Preserve raw compatibility counters separately. Core completion
        // checks use CreatureOrGOCount in the status row (not slot counters).
        for (auto const& raw : entry.counted)
        {
            bool item = raw.source == AWQuestie::SlotSource::Item;
            auto kind = item ? ConditionKind::Item : raw.target > 0 ? ConditionKind::CreatureCredit :
                raw.target < 0 ? ConditionKind::ObjectCredit : ConditionKind::UnknownCredit;
            uint32 target = static_cast<uint32>(raw.target < 0 ? -raw.target : raw.target);
            std::optional<std::int64_t> actual;
            if (progress)
                actual = item ? progress->ItemCount[raw.slot] : progress->CreatureOrGOCount[raw.slot];
            bool flag = item ? entry.deliver : (entry.kill || entry.cast || entry.speakTo);
            entry.conditions.push_back(CountCondition(kind, raw.slot, target, raw.required,
                actual, flag && target && raw.required));
        }
        if (entry.explorationOrEvent)
        {
            std::optional<std::int64_t> actual;
            if (progress) actual = progress->Explored ? 1 : 0;
            entry.conditions.push_back(CountCondition(ConditionKind::ExplorationEvent, 0, 0, 1, actual, true));
        }
        if (entry.playersSlainRequired || entry.playerKill)
        {
            std::optional<std::int64_t> actual;
            if (progress) actual = progress->PlayerCount;
            entry.conditions.push_back(CountCondition(ConditionKind::PlayerKills, 0, 0,
                entry.playersSlainRequired, actual, entry.playerKill && entry.playersSlainRequired));
        }
        for (uint8 slot = 0; slot < 2; ++slot)
        {
            uint32 faction = slot == 0 ? entry.reputationFaction1 : entry.reputationFaction2;
            if (!faction) continue;
            int32 threshold = slot == 0 ? quest.GetRepObjectiveValue() : quest.GetRepObjectiveValue2();
            std::optional<std::int64_t> actual;
            if (FactionEntry const* info = sFactionStore.LookupEntry(faction))
                if (player->GetReputationMgr().GetState(info))
                    actual = player->GetReputationMgr().GetReputation(info);
            // Negative/zero standing thresholds are meaningful, unlike raw
            // counted objectives. Unknown faction/state is not standing zero.
            entry.conditions.push_back(CountCondition(ConditionKind::Reputation, slot, faction,
                threshold, actual, true));
        }
        if (entry.rewardOrRequiredMoney < 0)
        {
            // Promote before negation so INT32_MIN is well defined. Only
            // disclose sufficiency, never the character's actual wallet.
            auto required = -static_cast<std::int64_t>(entry.rewardOrRequiredMoney);
            entry.conditions.push_back({ConditionKind::RequiredMoney, 0, 0, required,
                std::nullopt, player->HasEnoughMoney(static_cast<uint32>(required))});
        }
        if (entry.timed || quest.GetTimeAllowed())
        {
            std::optional<std::int64_t> actual;
            if (progress) actual = progress->Timer;
            // A timer is a validity condition, not a count to accumulate.
            // Do not infer lifecycle from zero time (complete/failed can have
            // different sentinel states). Only describe the raw live timer.
            std::optional<bool> running;
            if (entry.timed && actual && entry.activeLifecycle == AWQuestie::QuestLifecycle::Incomplete)
                running = *actual > 0;
            entry.conditions.push_back({ConditionKind::Timer, 0, 0,
                static_cast<std::int64_t>(quest.GetTimeAllowed()) * 1000, actual, running});
        }
    }

    // Read all occupied quest slots, including unsupported, event-only,
    // no-objective and failed quests. This is a value snapshot, not a wire
    // projection; the legacy state remains byte-for-byte compatible.
    enum class StateDetail { Native, Compatibility };

    AWQuestie::CharacterState<ObjectGuid> CollectCharacter(Player* player, StateDetail detail = StateDetail::Native)
    {
        AWQuestie::CharacterState<ObjectGuid> state{player->GetGUID(), {}};
        auto const& statuses = player->getQuestStatusMap();
        for (uint16 logSlot = 0; logSlot < MAX_QUEST_LOG_SIZE; ++logSlot)
        {
            uint32 id = player->GetQuestSlotQuestId(logSlot);
            if (!id)
                continue;
            AWQuestie::QuestState entry{};
            entry.id = id;
            entry.logSlot = logSlot;
            entry.nativeCaptured = detail == StateDetail::Native;
            entry.lifecycle = Lifecycle(player->GetQuestStatus(id));
            if (detail == StateDetail::Native)
            {
                entry.rawSlotState = player->GetQuestSlotState(logSlot);
                entry.rawSlotTime = player->GetQuestSlotTime(logSlot);
            }
            auto status = statuses.find(id);
            QuestStatusData const* progress = status == statuses.end() ? nullptr : &status->second;
            entry.statusRowKnown = progress != nullptr;
            if (progress)
                entry.activeLifecycle = Lifecycle(progress->Status);
            if (Quest const* quest = sObjectMgr->GetQuestTemplate(id))
            {
                entry.templateKnown = true;
                entry.kill = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_KILL);
                entry.cast = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_CAST);
                entry.explorationOrEvent = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_EXPLORATION_OR_EVENT);
                entry.playersSlainRequired = quest->GetPlayersSlain();
                entry.reputationFaction1 = quest->GetRepObjectiveFaction();
                entry.reputationFaction2 = quest->GetRepObjectiveFaction2();
                entry.rewardOrRequiredMoney = quest->GetRewOrReqMoney();
                for (uint8 slot = 0; slot < QUEST_OBJECTIVES_COUNT; ++slot)
                    if (quest->RequiredNpcOrGo[slot] || quest->RequiredNpcOrGoCount[slot])
                        entry.counted.push_back({AWQuestie::SlotSource::NpcOrGameObject, slot,
                            quest->RequiredNpcOrGo[slot], quest->RequiredNpcOrGoCount[slot],
                            player->GetQuestSlotCounter(logSlot, slot)});
                for (uint8 slot = 0; slot < QUEST_ITEM_OBJECTIVES_COUNT; ++slot)
                    if (quest->RequiredItemId[slot] || quest->RequiredItemCount[slot])
                    {
                        std::optional<uint32> done;
                        if (progress) done = progress->ItemCount[slot];
                        entry.counted.push_back({AWQuestie::SlotSource::Item, slot,
                            quest->RequiredItemId[slot], quest->RequiredItemCount[slot], done});
                    }
                if (detail == StateDetail::Native)
                {
                    entry.deliver = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_DELIVER);
                    entry.speakTo = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_SPEAKTO);
                    entry.playerKill = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_PLAYER_KILL);
                    entry.timed = quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_TIMED);
                    entry.zoneOrSort = quest->GetZoneOrSort();
                    entry.questLevel = quest->GetQuestLevel();
                    entry.questFlags = quest->GetFlags();
                    entry.questMethod = quest->GetQuestMethod();
                    entry.repeatable = quest->IsRepeatable();
                    entry.seasonal = quest->IsSeasonal();
                    CollectConditions(player, *quest, progress, entry);
                }
            }
            state.quests.push_back(std::move(entry));
        }
        return state;
    }

    Group* OrdinaryParty(Player* player)
    {
        Group* group = player ? player->GetGroup() : nullptr;
        return group && group->IsMember(player->GetGUID()) &&
            !group->isRaidGroup() && !group->isBGGroup() && !group->isBFGroup() ? group : nullptr;
    }

    // Source membership, not account ownership or addon installation, is the
    // authority for read-only party progress. Never publish the recipient's
    // own quests (Questie already has them locally). No Playerbots API needed.
    PartyState CollectPartyState(Player* receiver, ChatHandler* trace = nullptr,
        ObjectGuid inspectBot = {}, uint32 inspectQuest = 0)
    {
        PartyState state;
        Group* group = OrdinaryParty(receiver);
        if (!Human(receiver) || !group)
            return state;
        for (auto const& member : group->GetMemberSlots())
        {
            if (member.guid == receiver->GetGUID())
                continue;
            Player* source = ObjectAccessor::FindPlayer(member.guid);
            bool eligible = Ready(source) && source->GetGroup() == group;
            if (trace && member.guid == inspectBot)
                trace->PSendSysMessage("QFA.3 party source: ready={} headless={} quest {} in log={}",
                    eligible, eligible && source->GetSession()->IsHeadless(),
                    inspectQuest, eligible && InLog(source, inspectQuest));
            if (eligible)
                state.push_back(CollectCharacter(source, StateDetail::Compatibility));
        }
        return state;
    }

    // Future AWQP recipient view, unlike standard Questie projection: own
    // log even when solo, plus every current ordinary-party roster member.
    // Unavailable members retain identity but have no asserted quest state.
    using CatalogueState = std::vector<AWQuestie::CatalogueMember<ObjectGuid>>;

    CatalogueState CollectCatalogue(Player* receiver)
    {
        if (!Human(receiver)) return {};
        CatalogueState result;
        result.push_back({receiver->GetGUID(), receiver->GetName(), CollectCharacter(receiver)});
        if (Group* party = OrdinaryParty(receiver))
            for (auto const& member : party->GetMemberSlots())
            {
                if (member.guid == receiver->GetGUID()) continue;
                Player* source = ObjectAccessor::FindPlayer(member.guid);
                if (Ready(source) && source->GetGroup() == party)
                    result.push_back({member.guid, source->GetName(), CollectCharacter(source)});
                else
                    result.push_back({member.guid, member.name, std::nullopt});
            }
        return result;
    }

    // Preserve QP.4 single-objective compatibility; only expand when the
    // complete multi-objective shape matches the pinned Questie layout.
    // Inspection reports the same eligibility, progress, and rejection details
    // from the collected value state, not a second read of live quest data.
    Sync::Objectives Collect(Player* receiver, ChatHandler* trace = nullptr,
        ObjectGuid inspectBot = {}, uint32 inspectQuest = 0)
    {
        Sync::Objectives desired;
        for (auto const& character : CollectPartyState(receiver, trace, inspectBot, inspectQuest))
            for (auto const& quest : character.quests)
            {
                auto projected = AWQuestie::ProjectLegacy(quest);
                bool inspect = trace && character.guid == inspectBot && quest.id == inspectQuest;
                if (inspect)
                {
                    trace->PSendSysMessage("QP.4 quest {} basic candidate: creature={} item={}",
                        quest.id, projected.creature, projected.item);
                    if (projected.creature || projected.item)
                        trace->PSendSysMessage("QP.4 quest {}: lifecycle={} kill={} cast={} explore={} player-kills={} rep1={} rep2={} money={}",
                            quest.id, AWQuestie::LifecycleName(quest.lifecycle), quest.kill, quest.cast, quest.explorationOrEvent,
                            quest.playersSlainRequired, quest.reputationFaction1, quest.reputationFaction2,
                            quest.rewardOrRequiredMoney);
                    if (projected.missingItemProgress)
                        trace->SendSysMessage("QP.4 missing quest status row for item objective.");
                    if (projected.selected)
                    {
                        auto const& slot = *projected.selected;
                        trace->PSendSysMessage("QP.4 quest {} objective: {} {} slot={} actual={}/{}",
                            quest.id, projected.item ? "item" : "creature", slot.target, uint32(slot.slot),
                            *slot.done, slot.required);
                    }
                }
                if (projected.objective)
                    desired.emplace(Sync::Key{character.guid, quest.id},
                        AWQuestie::ObjectiveVector{{*projected.objective}});
                else if (quest.counted.size() >= 2)
                {
                    auto multi = AWQuestie::ProjectMulti(quest);
                    if (inspect)
                    {
                        trace->PSendSysMessage("QFA.2 quest {} multi projection: {} ({})",
                            quest.id, AWQuestie::MultiResultName(multi.result), multi.objectives.values.size());
                        for (auto const& obj : multi.objectives.values)
                            trace->PSendSysMessage("QFA.2 objective {} {} actual={}/{}",
                                obj.type == ObjectiveType::Item ? "item" : "creature",
                                obj.entity, obj.done, obj.required);
                    }
                    if (multi.result == AWQuestie::MultiResult::Eligible)
                        desired.emplace(Sync::Key{character.guid, quest.id}, std::move(multi.objectives));
                }
            }
        return desired;
    }

    bool Queue(Player* receiver, Message kind, Sync::Key const& key, AWQuestie::ObjectiveVector const& objective)
    {
        std::string wire = AWQuestie::Wire::EncodeForDelivery(kind, key.second, objective.values);
        if (wire.empty())
            return false;

        // Use GUIDs, not a stored Player*, so a previously advertised quest can
        // be removed even after its source logs out. Never broadcast the packet.
        // Snapshots and departure cleanup use WHISPER; updates use PARTY.
        WorldPacket packet;
        ChatHandler::BuildChatPacket(packet, kind == Message::Update ? CHAT_MSG_PARTY : CHAT_MSG_WHISPER,
            LANG_ADDON, key.first, receiver->GetGUID(), wire, 0);
        receiver->GetSession()->SendPacket(&packet);
        return true;
    }

    // A GM asks for a one-shot trace; the normal world tick performs it.
    // Retain only GUIDs, never raw game/session pointers across threads.
    struct InspectRequest
    {
        ObjectGuid bot;
        uint32 quest;
        bool native = false;
        bool catalogue = false;
    };

    std::mutex inspectMutex;
    std::map<ObjectGuid, InspectRequest> pendingInspections;

    void RequestInspect(ObjectGuid receiver, ObjectGuid bot, uint32 quest, bool native = false, bool catalogue = false)
    {
        std::lock_guard<std::mutex> guard(inspectMutex);
        pendingInspections.insert_or_assign(receiver, InspectRequest{bot, quest, native, catalogue});
    }

    template<class T>
    std::string KnownValue(std::optional<T> const& value)
    {
        return value ? std::to_string(*value) : "unknown";
    }

    std::string KnownCondition(std::optional<bool> const& value)
    {
        return value ? (*value ? "yes" : "no") : "unknown";
    }

    void PrintNativeQuest(ChatHandler& trace, AWQuestie::QuestState const& q)
    {
        trace.PSendSysMessage("QFA.4 quest {} slot={} lifecycle={} template={} status-row={} conditions={} repeatable={} seasonal={}",
            q.id, q.logSlot, AWQuestie::LifecycleName(q.activeLifecycle), q.templateKnown,
            q.statusRowKnown, q.conditions.size(), q.repeatable, q.seasonal);
        trace.PSendSysMessage("QFA.4 raw slot-state={} slot-time={} zone/sort={} level={} method={} flags={}",
            q.rawSlotState, q.rawSlotTime, q.zoneOrSort, q.questLevel, q.questMethod, q.questFlags);
        for (auto const& c : q.conditions)
            trace.PSendSysMessage("QFA.4 {} slot={} target={} actual={} required={} satisfied={}",
                AWQuestie::ConditionName(c.kind), uint32(c.slot), c.target,
                c.kind == ConditionKind::RequiredMoney ? "not exposed" : KnownValue(c.actual),
                c.required, KnownCondition(c.satisfied));
    }

    void RunNativeInspection(Player* receiver, InspectRequest const& request, ChatHandler& trace)
    {
        if (!Enabled()) return;
        if (request.catalogue)
        {
            for (auto const& member : CollectCatalogue(receiver))
            {
                if (!member.state)
                {
                    trace.PSendSysMessage("QFA.4 catalogue {} unavailable (quest log unknown)", member.name);
                    continue;
                }
                std::string ids;
                for (auto const& quest : member.state->quests)
                    ids += (ids.empty() ? "" : ",") + std::to_string(quest.id);
                trace.PSendSysMessage("QFA.4 catalogue {} active={} IDs={}", member.name,
                    member.state->quests.size(), ids.empty() ? "(none)" : ids);
            }
            return;
        }
        Player* source = request.bot == receiver->GetGUID() ? receiver : ObjectAccessor::FindPlayer(request.bot);
        // Revalidate scope at execution, not just on the GM command thread.
        Group* party = OrdinaryParty(receiver);
        if (!Ready(source) || (source != receiver && (!party || source->GetGroup() != party ||
            !party->IsMember(source->GetGUID()))))
        {
            trace.SendSysMessage("QFA.4 source no longer ready in your ordinary party.");
            return;
        }
        auto state = CollectCharacter(source);
        trace.PSendSysMessage("QFA.4 source {} active quests={}", source->GetName(), state.quests.size());
        for (auto const& quest : state.quests)
            if (quest.id == request.quest)
            {
                PrintNativeQuest(trace, quest);
                return;
            }
        trace.PSendSysMessage("QFA.4 quest {} not in active quest log.", request.quest);
    }

    void RunInspections()
    {
        std::map<ObjectGuid, InspectRequest> requests;
        {
            std::lock_guard<std::mutex> guard(inspectMutex);
            requests.swap(pendingInspections);
        }
        for (auto const& [guid, request] : requests)
        {
            Player* receiver = ObjectAccessor::FindPlayer(guid);
            bool accessor = bool(receiver);
            bool sessionMap = false;
            for (auto const& [account, session] : sWorldSessionMgr->GetAllSessions())
                if (session && session->GetPlayer() && session->GetPlayer()->GetGUID() == guid)
                {
                    sessionMap = true;
                    receiver = session->GetPlayer();
                    break;
                }
            if (!receiver || !receiver->GetSession() || receiver->GetSession()->IsHeadless() ||
                receiver->GetSession()->GetSecurity() < SEC_GAMEMASTER)
                continue;

            ChatHandler trace(receiver->GetSession());
            bool active = AutoEnabled();
            bool addon = sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL);
            trace.PSendSysMessage("QP.4 world tick: {} auto={} addon={} session-map={} accessor={} ready={} loading={} logout={}",
                receiver->GetName(), active, addon, sessionMap, accessor, Human(receiver),
                receiver->GetSession()->PlayerLoading(), receiver->GetSession()->PlayerLogout());
            if (!Human(receiver))
            {
                trace.SendSysMessage("QP.4 inspection stopped: human recipient is not ready.");
                continue;
            }
            if (request.native)
            {
                RunNativeInspection(receiver, request, trace);
                continue;
            }
            Sync::Objectives desired = Collect(receiver, &trace, request.bot, request.quest);
            auto it = desired.find(Sync::Key{request.bot, request.quest});
            trace.PSendSysMessage("QFA.3 collector: {} eligible quests; requested quest eligible={}",
                desired.size(), it != desired.end());
            if (it != desired.end() && active && addon)
            {
                // Probe the *same* automatic packet builder with actual data,
                // directly to this GM. Do not mutate the reconciliation cache.
                bool queued = Queue(receiver, Message::Snapshot, it->first, it->second);
                trace.PSendSysMessage("QFA.2 real snapshot probe: quest {} objectives={} queued={}",
                    request.quest, it->second.values.size(), queued);
            }
        }
    }

    // Chat hooks run on session/map threads. Queue only authenticated source
    // GUIDs; all collection, cache decisions and delivery stay on the world
    // thread. A bounded set coalesces repeated requests before each poll.
    constexpr std::size_t MaxPendingRefresh = 1024;
    std::mutex refreshMutex;
    std::set<ObjectGuid> pendingRefresh;

    void RequestRefresh(ObjectGuid recipient)
    {
        std::lock_guard guard(refreshMutex);
        if (pendingRefresh.size() < MaxPendingRefresh)
            pendingRefresh.insert(recipient);
    }

    std::set<ObjectGuid> TakeRefreshRequests()
    {
        std::set<ObjectGuid> requests;
        std::lock_guard guard(refreshMutex);
        requests.swap(pendingRefresh);
        return requests;
    }

    class AWQuestieRequestChat final : public PlayerScript
    {
    public:
        AWQuestieRequestChat() : PlayerScript("AWQuestieRequestChat", {
            PLAYERHOOK_CAN_PLAYER_USE_GROUP_CHAT, PLAYERHOOK_ON_LOGIN }) {}

        bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 lang,
            std::string& msg, Group* group) override
        {
            if (lang == LANG_ADDON && (type == CHAT_MSG_PARTY || type == CHAT_MSG_PARTY_LEADER) &&
                AWQuestie::FullLogRequest::Matches(msg) && AutoEnabled() &&
                sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL) && Human(player) &&
                group && OrdinaryParty(player) == group)
                RequestRefresh(player->GetGUID());
            // Native Questie still handles its own requests and responses.
            // Never block, rewrite or trust native progress as server state.
            return true;
        }

        void OnPlayerLogin(Player* player) override
        {
            if (AutoEnabled() && player && player->GetSession() && !player->GetSession()->IsHeadless())
                RequestRefresh(player->GetGUID());
        }
    };

    class AWQuestieForAllWorld final : public WorldScript
    {
    public:
        AWQuestieForAllWorld() : WorldScript("AWQuestieForAllWorld") { }

        void OnAfterConfigLoad(bool reload) override
        {
            LOG_INFO("module", "AWQuestieForAll QP.4 v1.0 {} - diagnostics {}, automatic sync {}",
                reload ? "reloaded" : "initialised", Enabled() ? "enabled" : "disabled",
                AutoEnabled() ? "enabled" : "disabled");
            LOG_INFO("module", "AWQuestieForAll QFA.1 v1.0 {} - common quest-state collector, QP.4 compatibility projection",
                reload ? "reloaded" : "initialised");
            LOG_INFO("module", "AWQuestieForAll QFA.2 v1.0 {} - verified multi-objective Questie projection",
                reload ? "reloaded" : "initialised");
            LOG_INFO("module", "AWQuestieForAll QFA.3 v1.0 {} - party-wide sources and Questie full-log requests",
                reload ? "reloaded" : "initialised");
            LOG_INFO("module", "AWQuestieForAll QFA.4 v1.0 {} - native quest catalogue and conditions",
                reload ? "reloaded" : "initialised");
        }

        void OnUpdate(uint32 diff) override
        {
            // OnWorldUpdate is called after map updates, on the world thread.
            // Quest progress is read only here, not in map-thread chat callbacks.
            if (diff < remaining)
            {
                remaining -= diff;
                return;
            }
            remaining = 1000; // coalesce slow ticks; never run a catch-up burst
            RunInspections();
            bool active = AutoEnabled();
            auto requests = TakeRefreshRequests();
            if (!active && recipients.empty())
                return;
            // No addon packets while the core channel is disabled. Preserve
            // previous advertisements so re-enabling can reconcile removals.
            if (!sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL))
            {
                for (auto& [guid, state] : recipients)
                    state.polls = 30;
                return;
            }

            std::set<ObjectGuid> connected;
            for (auto const& [account, session] : sWorldSessionMgr->GetAllSessions())
            {
                if (!session || session->IsHeadless() || session->PlayerLogout())
                    continue;
                Player* receiver = session->GetPlayer();
                if (!receiver)
                    continue;
                ObjectGuid guid = receiver->GetGUID();
                connected.insert(guid);

                auto it = recipients.find(guid);
                if (!Human(receiver))
                {
                    if (it != recipients.end())
                        it->second.polls = 30; // re-send after a map transfer
                    continue;
                }

                Sync::Objectives desired;
                if (active)
                    desired = Collect(receiver);
                if (it == recipients.end())
                {
                    if (desired.empty())
                        continue;
                    it = recipients.try_emplace(guid).first;
                }

                auto& state = it->second;
                // Ordinary deltas are unchanged. Requests refresh this recipient
                // only, with at most one forced catalogue per two world polls;
                // a request during cooldown is deferred, never lost to it.
                Group* party = OrdinaryParty(receiver);
                ObjectGuid partyGuid = party ? party->GetGUID() : ObjectGuid{};
                bool partyChanged = state.party != partyGuid;
                state.party = partyGuid;
                if (state.cooldown)
                    --state.cooldown;
                state.requested = active && (state.requested || requests.contains(guid));
                bool requested = state.requested && !state.cooldown;
                bool refresh = ++state.polls >= 30 || requested || partyChanged;
                if (requested && sConfigMgr->GetOption<bool>("AWQuestieForAll.DevelopmentProbe", false))
                    LOG_INFO("module", "QFA.3 full-log refresh: recipient={} supported quests={}",
                        receiver->GetName(), desired.size());
                if (refresh)
                {
                    state.requested = false;
                    state.cooldown = 2;
                }
                state.sync.Reconcile(desired, refresh,
                    [receiver](Message kind, Sync::Key const& key, AWQuestie::ObjectiveVector const& obj)
                    {
                        return Queue(receiver, kind, key, obj);
                    });
                if (refresh)
                    state.polls = 0;
                if (state.sync.Empty())
                    recipients.erase(it);
            }

            // A disconnected client has no remote cache to clean. Do not keep
            // references or cached quest state for offline characters.
            for (auto it = recipients.begin(); it != recipients.end(); )
                if (!connected.contains(it->first))
                    it = recipients.erase(it);
                else
                    ++it;
        }

    private:
        struct Recipient
        {
            Sync sync;
            uint32 polls = 0;
            uint32 cooldown = 0;
            bool requested = false;
            ObjectGuid party{};
        };

        uint32 remaining = 1000;
        std::map<ObjectGuid, Recipient> recipients;
    };

    class AWQuestieCommands final : public CommandScript
    {
    public:
        AWQuestieCommands() : CommandScript("AWQuestieCommands") { }

        ChatCommandTable GetCommands() const override
        {
            static ChatCommandTable actions =
            {
                { "list",   List,   SEC_GAMEMASTER, Console::No },
                { "inspect", Inspect, SEC_GAMEMASTER, Console::No },
                { "state", NativeState, SEC_GAMEMASTER, Console::No },
                { "catalogue", Catalogue, SEC_GAMEMASTER, Console::No },
                { "show",   Show,   SEC_GAMEMASTER, Console::No },
                { "update", Update, SEC_GAMEMASTER, Console::No },
                { "remove", Remove, SEC_GAMEMASTER, Console::No }
            };
            static ChatCommandTable root = { { "awqp", actions } };
            return root;
        }

    private:
        static Player* Target(ChatHandler* handler, bool headless = true)
        {
            WorldSession* session = handler->GetSession();
            if (!session || !session->GetPlayer() || session->IsHeadless() ||
                session->GetSecurity() < SEC_GAMEMASTER)
                return nullptr;
            if (!Enabled() || !sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL))
            {
                handler->SendSysMessage("QP.2 requires AWQuestieForAll and addon messages enabled.");
                return nullptr;
            }
            Player* player = session->GetPlayer();
            Player* bot = handler->getSelectedPlayer();
            if (!bot || bot == player || !bot->IsInWorld() || !bot->GetSession() ||
                (headless && !bot->GetSession()->IsHeadless()) || !player->GetGroup() ||
                player->GetGroup() != bot->GetGroup() || player->GetGroup()->isRaidGroup())
            {
                handler->SendSysMessage(headless ? "QP.2 requires a selected headless member of your non-raid party." :
                    "QFA.3 inspection requires a selected member of your non-raid party.");
                return nullptr;
            }
            return bot;
        }

        static bool List(ChatHandler* handler)
        {
            Player* bot = Target(handler);
            if (!bot)
                return true;
            Player* player = handler->GetSession()->GetPlayer();
            bool found = false;
            for (uint8 i = 0; i < MAX_QUEST_LOG_SIZE; ++i)
            {
                uint32 id = player->GetQuestSlotQuestId(i);
                if (Quest const* quest = Candidate(bot, id))
                {
                    handler->PSendSysMessage("QP.2 {} - quest {} ({}), creature {}, required {}",
                        bot->GetName(), id, quest->GetTitle(), quest->RequiredNpcOrGo[0],
                        uint32(quest->RequiredNpcOrGoCount[0]));
                    found = true;
                }
            }
            if (!found)
                handler->SendSysMessage("QP.2 found no shared single-creature quest. Check both quest logs.");
            return true;
        }

        static bool Inspect(ChatHandler* handler, uint32 id)
        {
            Player* bot = Target(handler, false);
            if (!bot || !id)
                return true;
            RequestInspect(handler->GetSession()->GetPlayer()->GetGUID(), bot->GetGUID(), id);
            handler->SendSysMessage("QP.4 inspection queued; expect a trace on the next world poll.");
            return true;
        }

        static Player* NativeReceiver(ChatHandler* handler)
        {
            auto* session = handler->GetSession();
            if (!session || session->GetSecurity() < SEC_GAMEMASTER || !Human(session->GetPlayer()) || !Enabled())
                return nullptr;
            return session->GetPlayer();
        }

        static bool NativeState(ChatHandler* handler, uint32 id)
        {
            auto* receiver = NativeReceiver(handler);
            if (!receiver || !id) return true;
            auto* source = handler->getSelectedPlayer();
            if (!source)
            {
                handler->SendSysMessage("QFA.4 select yourself or a ready party member.");
                return true;
            }
            Group* party = OrdinaryParty(receiver);
            if (!Ready(source) || (source != receiver && (!party || source->GetGroup() != party ||
                !party->IsMember(source->GetGUID()))))
            {
                handler->SendSysMessage("QFA.4 select yourself or a ready member of your ordinary party.");
                return true;
            }
            RequestInspect(receiver->GetGUID(), source->GetGUID(), id, true);
            handler->SendSysMessage("QFA.4 native state inspection queued.");
            return true;
        }

        static bool Catalogue(ChatHandler* handler)
        {
            auto* receiver = NativeReceiver(handler);
            if (!receiver) return true;
            RequestInspect(receiver->GetGUID(), receiver->GetGUID(), 0, true, true);
            handler->SendSysMessage("QFA.4 native catalogue inspection queued.");
            return true;
        }

        static bool Send(ChatHandler* handler, Message kind, uint32 id, uint32 count)
        {
            if (AutoEnabled())
            {
                handler->SendSysMessage("Turn AWQuestieForAll.AutoSync off before sending synthetic QP.2 packets.");
                return true;
            }
            Player* bot = Target(handler);
            if (!bot)
                return true;
            Player* player = handler->GetSession()->GetPlayer();
            uint32 mob = 0;
            uint32 required = 0;
            // Allow cleanup after either character has abandoned the quest.
            if (kind != Message::Remove)
            {
                Quest const* quest = Candidate(bot, id);
                if (!quest || !InLog(player, id))
                {
                    handler->SendSysMessage("Choose a shared quest from .awqp list.");
                    return true;
                }
                mob = static_cast<uint32>(quest->RequiredNpcOrGo[0]);
                required = quest->RequiredNpcOrGoCount[0];
                if (count > required)
                {
                    handler->PSendSysMessage("QP.2 count must be between 0 and {}.", required);
                    return true;
                }
            }

            std::string wire = AWQuestie::Wire::Encode(kind, id, mob, count, required);
            if (wire.empty())
            {
                handler->SendSysMessage("QP.2 refused invalid or oversized Questie message.");
                return true;
            }

            // Preserve the addon channel type but never broadcast to the group.
            ChatMsg type = kind == Message::Snapshot ? CHAT_MSG_WHISPER : CHAT_MSG_PARTY;
            WorldPacket packet;
            ChatHandler::BuildChatPacket(packet, type, LANG_ADDON, bot, player, wire);
            handler->GetSession()->SendPacket(&packet);
            handler->PSendSysMessage("QP.2 queued msg {} from {} for quest {} ({} bytes) to you only.",
                static_cast<unsigned>(kind), bot->GetName(), id, wire.size());
            return true;
        }

        static bool Show(ChatHandler* h, uint32 id, uint32 n)   { return Send(h, Message::Snapshot, id, n); }
        static bool Update(ChatHandler* h, uint32 id, uint32 n) { return Send(h, Message::Update, id, n); }
        static bool Remove(ChatHandler* h, uint32 id)           { return Send(h, Message::Remove, id, 0); }
    };
}

void AddAWQuestieForAllScripts()
{
    new AWQuestieForAllWorld();
    new AWQuestieRequestChat();
    new AWQuestieCommands();
}
