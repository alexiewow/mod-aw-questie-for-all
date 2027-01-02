#include "AWQuestieWire.h"
#include "AWQuestieProtocol.h"
#include "AWQuestieMetadataCache.h"
#include "AWQuestieAbandon.h"
#include "AWQuestieBotAccess.h"
#include "AWQuestieBotFeedback.h"
#if AWQ_PLAYERBOTS_API
#include "QuestPackets.h"
#endif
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
#include "GossipDef.h"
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
#include <atomic>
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

    // QFA.5a: AWQP is opt-in and independent of the standard projection.
    namespace AP = AWQuestie::Protocol;
    bool AWProtocolEnabled()
    {
        return Enabled() && sConfigMgr->GetOption<bool>("AWQuestieForAll.Protocol.AlexieWoW", false);
    }

    void SendAW(Player* recipient, std::string const& wire)
    {
        if (wire.size() > 240) return;
        WorldPacket packet;
        ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, recipient, recipient, wire);
        recipient->GetSession()->SendPacket(&packet);
    }

    template<class T> std::string AWKnown(std::optional<T> const& value)
    { return value ? std::to_string(*value) : "?"; }

    // Locale belongs to the recipient, never the quest holder.
    std::string Localized(std::string value, std::vector<std::string> const* locales, int locale)
    {
        if (locales) ObjectMgr::GetLocaleString(*locales, locale, value);
        return value;
    }

    std::string BoundedHex(std::string const& value, std::size_t max)
    {
        // Omit rather than cut a UTF-8 sequence or fabricate a label.
        return value.size() <= max ? AP::Hex(value) : "?";
    }

    char const* ObjectiveClass(AWQuestie::QuestState const& q, NativeCondition const& c)
    {
        // Native regular candidates, not a claim that every client-side
        // Questie correction exposes exactly this leaderboard. Unknown is
        // deliberate for event/PvP/reputation and malformed objectives.
        switch (c.kind)
        {
            case ConditionKind::CreatureCredit:
            case ConditionKind::ObjectCredit:
                return c.target && c.required > 0 && (q.kill || q.cast || q.speakTo) ? "R" : "?";
            case ConditionKind::Item:
                return c.target && c.required > 0 && q.deliver ? "R" : "?";
            case ConditionKind::RequiredMoney:
            case ConditionKind::Timer: return "S";
            default: return "?";
        }
    }

    std::string ConditionLabel(Quest const& q, QuestLocale const* loc, NativeCondition const& c, int locale)
    {
        std::string label;
        switch (c.kind)
        {
            case ConditionKind::CreatureCredit:
            case ConditionKind::ObjectCredit:
            {
                if (c.slot < QUEST_OBJECTIVES_COUNT)
                {
                    label = Localized(q.ObjectiveText[c.slot], loc && c.slot < loc->ObjectiveText.size() ?
                        &loc->ObjectiveText[c.slot] : nullptr, locale);
                    if (!label.empty()) return label;
                }
                if (c.kind == ConditionKind::CreatureCredit)
                {
                    if (auto const* entity = sObjectMgr->GetCreatureTemplate(c.target)) label = entity->Name;
                    if (auto const* l = sObjectMgr->GetCreatureLocale(c.target)) label = Localized(label, &l->Name, locale);
                }
                else
                {
                    if (auto const* entity = sObjectMgr->GetGameObjectTemplate(c.target)) label = entity->name;
                    if (auto const* l = sObjectMgr->GetGameObjectLocale(c.target)) label = Localized(label, &l->Name, locale);
                }
                break;
            }
            case ConditionKind::Item:
                if (auto const* entity = sObjectMgr->GetItemTemplate(c.target)) label = entity->Name1;
                if (auto const* l = sObjectMgr->GetItemLocale(c.target)) label = Localized(label, &l->Name, locale);
                break;
            case ConditionKind::ExplorationEvent:
                label = Localized(q.GetAreaDescription(), loc ? &loc->AreaDescription : nullptr, locale);
                if (label.empty()) label = Localized(q.GetObjectives(), loc ? &loc->Objectives : nullptr, locale);
                break;
            default: break; // client-localised generic kind if no exact label
        }
        return label;
    }

    namespace Meta=AWQuestie::Metadata;
    Meta::Cache metadataCache;
    // Config callbacks only signal; the world poll owns the cache.
    std::atomic<bool> metadataInvalidation{false};
    std::uint64_t metadataGeneration=1;
    std::uint64_t batchRequests=0, batchRecords=0, batchMessages=0, batchWireBytes=0;

    std::pair<std::size_t,std::chrono::seconds> CacheSettings()
    {
        auto count=sConfigMgr->GetOption<int32>("AWQuestieForAll.CacheSize",1000);
        auto expiry=sConfigMgr->GetOption<int32>("AWQuestieForAll.CacheExpire",3600);
        return {count<0 ? Meta::MaxEntries : static_cast<std::size_t>(count),
            expiry<0 ? Meta::Lifetime : std::chrono::seconds(expiry)};
    }

    std::string BuildQuestMetadata(AWQuestie::QuestState const& state, int locale, Quest const* q)
    {
        auto const* loc = sObjectMgr->GetQuestLocale(state.id);
        auto field = [&](std::string const& base, std::vector<std::string> QuestLocale::* member, std::size_t max)
        { return BoundedHex(Localized(base, loc ? &(loc->*member) : nullptr, locale), max); };
        std::string row = std::to_string(locale)+","+std::to_string(q->GetType())+","+
            std::to_string(q->GetQuestMethod())+","+(state.repeatable ? "1" : "0")+","+(state.seasonal ? "1" : "0")+","+
            field(q->GetTitle(), &QuestLocale::Title, 256)+","+
            field(q->GetObjectives(), &QuestLocale::Objectives, 1024)+","+
            field(q->GetDetails(), &QuestLocale::Details, 2048)+","+
            field(q->GetAreaDescription(), &QuestLocale::AreaDescription, 512)+","+
            field(q->GetCompletedText(), &QuestLocale::CompletedText, 512)+","+
            field(q->GetOfferRewardText(), &QuestLocale::OfferRewardText, 512);
        for (auto const& c : state.conditions)
            row += ";"+std::to_string(static_cast<unsigned>(c.kind))+","+std::to_string(c.slot)+","+
                std::to_string(c.target)+","+BoundedHex(ConditionLabel(*q, loc, c, locale), 160);
        return row;
    }

    std::string QuestMetadata(AWQuestie::QuestState const& state, int locale)
    {
        // Authorisation remains in BuildAWView, before reaching this cache.
        // The template must still exist even when a cached row is available.
        auto const* q = sObjectMgr->GetQuestTemplate(state.id);
        if (!q) return {};
        // Only static fields used by the v2 serializer, not raw progress.
        // If template objective identities change, do not reuse old labels.
        std::string schema = std::to_string(q->GetType())+","+
            std::to_string(q->GetQuestMethod())+","+
            (state.repeatable ? "1" : "0")+","+(state.seasonal ? "1" : "0");
        for (auto const& c : state.conditions)
            schema += ";"+std::to_string(static_cast<unsigned>(c.kind))+","+
                std::to_string(c.slot)+","+std::to_string(c.target);
        return metadataCache.Get({state.id,locale,2},std::move(schema),
            [&]{return BuildQuestMetadata(state,locale,q);});
    }

    namespace Abandon=AWQuestie::Abandon;
    namespace Bots=AWQuestie::BotAccess;
    Abandon::Policy AbandonPolicy()
    {
        return Abandon::Parse(sConfigMgr->GetOption<std::string>("AWQuestieForAll.AllowBotQuestAbandon","controlled"));
    }
    // Only live ordinary-party bots; no GM, party leader or addon shortcut.
    char const* AbandonPermission(Player* requester, Player* target, Abandon::Policy policy)
    {
        auto* party=OrdinaryParty(requester);
        if (!Human(requester) || !party || !target || target->GetGroup()!=party ||
            !party->IsMember(target->GetGUID())) return "not-party";
        if (!Ready(target)) return "unavailable";
        if (target==requester || !target->GetSession()->IsHeadless()) return "human-target";
        if (policy==Abandon::Policy::No || policy==Abandon::Policy::Invalid) return "policy-denied";
        if (!AWQ_PLAYERBOTS_API) return "unavailable-api";
        if (!Bots::Verified(target)) return "not-playerbot";
        if (policy==Abandon::Policy::Controlled)
        {
            auto owner=Bots::Controller(target);
            if (!owner || *owner!=requester->GetGUID()) return "not-controlled";
        }
        return nullptr;
    }
    ObjectGuid PartyIdentity(Player* requester)
    {
        auto* group=OrdinaryParty(requester);
        return group ? group->GetGUID() : ObjectGuid{};
    }
    // Resolve only through the live roster, never construct arbitrary GUIDs
    // from untrusted client input or search an unrelated player by name.
    Player* AbandonTarget(Player* requester,std::string const& guid)
    {
        if (auto* party=OrdinaryParty(requester))
            for (auto const& member:party->GetMemberSlots())
                if (AP::GuidText(member.guid)==guid)
                    return ObjectAccessor::FindPlayer(member.guid);
        return nullptr;
    }
    // Advertising is read-only: CanShareQuest and CanAddQuest may send
    // native failure packets, so invoke those only during an approved action.
    char const* BotRequestPermission(Player* requester,Player* source)
    {
        auto mode=sConfigMgr->GetOption<std::string>("AWQuestieForAll.AllowQuestRequestFromBots","controlled");
        if (mode!="controlled" && mode!="all") return "policy-denied";
        if (!Bots::Verified(source)) return "not-playerbot";
        if (mode=="controlled")
        {
            auto owner=Bots::Controller(source);
            if (!owner || *owner!=requester->GetGUID()) return "not-controlled";
        }
        return nullptr;
    }
    char const* RequestEligibility(Player* receiver,Player* source,uint32 id,bool share=false,bool mesh=false)
    {
        if (!Ready(receiver)) return "unavailable";
        auto* party=OrdinaryParty(receiver);
        if (!(mesh ? Ready(receiver) && Ready(source) : share ? Ready(receiver) && Human(source) : Human(receiver)) || !party || !Ready(source) || source==receiver ||
            source->GetGroup()!=party || !party->IsMember(source->GetGUID())) return "not-party";
        if (!receiver->IsInMap(source) || receiver->HasPendingBind() ||
            !receiver->CanInteractWithQuestGiver(source)) return "cannot-interact";
        if (receiver->GetDivider()) return "busy";
        if (InLog(receiver,id)) return "already-held";
        if (!InLog(source,id)) return "not-held";
        auto const* q=sObjectMgr->GetQuestTemplate(id);
        if (!q || !q->HasFlag(QUEST_FLAGS_SHARABLE) || q->IsAutoComplete() || !q->GetQuestMethod())
            return "not-shareable";
        if (uint32 item=q->GetSrcItemId())
            if (auto const* tmpl=sObjectMgr->GetItemTemplate(item); tmpl && tmpl->SellPrice>0)
                return "source-item-restricted";
        if (!receiver->CanTakeQuest(q,false)) return "ineligible";
        if (!receiver->SatisfyQuestLog(false)) return "capacity";
        return nullptr;
    }
    // Explicit outgoing sharing observes the same effective bot acceptance
    // policy as genuine native sharing. Human recipients receive a native
    // offer and decide for themselves, regardless of addon installation.
    char const* OutgoingPermission(Player* recipient)
    {
        if (!Ready(recipient)) return "unavailable";
        if (!recipient->GetSession()->IsHeadless()) return nullptr;
#if AWQ_PLAYERBOTS_API
        if (!Bots::Verified(recipient)) return "not-playerbot";
        namespace Share=AWQuestie::Sharing;
        auto mode=Share::Parse(sConfigMgr->GetOption<std::string>("AWQuestieForAll.BotsAutoAcceptQuests","strategy"));
        if (!mode || *mode==Share::Mode::Default) return "policy-denied";
        if (sConfigMgr->GetOption<bool>("AWQuestieForAll.AllowQuestSharePolicyOverride",true))
            if (auto owner=Bots::Controller(recipient))
                if (auto preference=Share::Preferences<ObjectGuid>::Get(*owner)) mode=preference;
        auto* ai=sPlayerbotsMgr.GetPlayerbotAI(recipient);
        bool strategy=*mode==Share::Mode::Strategy &&
            (ai->HasStrategy("quest",BOT_STATE_NON_COMBAT) || ai->HasStrategy("accept all quests",BOT_STATE_NON_COMBAT));
        return Share::Permits(*mode,strategy) ? nullptr : "policy-denied";
#else
        return "not-playerbot";
#endif
    }
    // The native acceptance handler can prompt additional party members
    // for PARTY_ACCEPT quests. Do not include these in an exact-edge batch.
    bool SynchQuestAllowed(uint32 id)
    {
        auto const* quest=sObjectMgr->GetQuestTemplate(id);
        return quest && !quest->HasFlag(QUEST_FLAGS_PARTY_ACCEPT);
    }
    unsigned AbandonStatus(Player* receiver,Player* source)
    {
        auto error=AbandonPermission(receiver,source,AbandonPolicy());
        if (!error) return 1;
        std::string_view reason=error;
        if (reason=="human-target") return 2;
        if (reason=="not-controlled") return 3;
        if (reason=="policy-denied") return 4;
        return 5;
    }

    // The timer is a continuously ticking native condition. Require all
    // other live row fields to match; a ticking timer alone is not a new
    // quest instance. Lifecycle, slot and all non-timer counters still match.
    std::string WithoutTimer(std::string const& row)
    {
        auto at=row.find(";8,");
        if (at==std::string::npos) return row;
        auto end=row.find(';',at+1);
        return row.substr(0,at)+(end==std::string::npos ? "" : row.substr(end));
    }

    struct AWView
    {
        AP::Records records;
        AP::Records scope; // identity and availability only
        bool metaEligible = false;
    };

    AWView BuildAWView(Player* receiver, unsigned version = 1, uint32 metadata = 0, bool management=false)
    {
        AWView view;
        int locale = receiver->GetSession()->GetSessionDbLocaleIndex();
        for (auto const& member : CollectCatalogue(receiver))
        {
            auto guid = AP::GuidText(member.guid);
            std::string key = "M" + guid;
            auto* source = member.guid == receiver->GetGUID() ? receiver : ObjectAccessor::FindPlayer(member.guid);
            std::string value = AP::Hex(member.name) + "," + (member.state ? "1" : "0") + "," +
                (member.state && Ready(source) ? (source->GetSession()->IsHeadless() ? "B" : "H") : "?");
            if (version >= 2)
                value += "," + (member.state && Ready(source) ? std::to_string(source->getClass()) : "?") + "," +
                    std::to_string(management && member.state && !AbandonPermission(receiver,source,AbandonPolicy()) ? Abandon::Capability : 0);
            view.records[key] = value;
            view.scope[key] = value;
            if (!member.state) continue;
            for (auto const& q : member.state->quests)
            {
                std::string title;
                if (auto const* tmpl = sObjectMgr->GetQuestTemplate(q.id))
                {
                    title = tmpl->GetTitle();
                    if (version >= 2)
                        if (auto const* loc = sObjectMgr->GetQuestLocale(q.id))
                            title = Localized(title, &loc->Title, locale);
                }
                if (version == 2 && metadata == q.id && !view.metaEligible)
                {
                    view.metaEligible = true;
                    auto meta = QuestMetadata(q, locale);
                    if (!meta.empty()) view.records["T"+std::to_string(q.id)] = std::move(meta);
                }
                // Keep the v1 row layout unchanged.
                if (title.size() > 256) title.clear();
                std::string row = std::to_string(static_cast<unsigned>(q.activeLifecycle)) + "," +
                    std::to_string(q.logSlot) + "," + std::to_string(q.zoneOrSort) + "," +
                    std::to_string(q.questLevel) + "," + std::to_string(q.questFlags) + "," +
                    (q.templateKnown ? "1" : "0") + "," + (q.statusRowKnown ? "1" : "0") + "," + AP::Hex(title);
                for (auto const& c : q.conditions)
                {
                    row += ";" + std::to_string(static_cast<unsigned>(c.kind)) + "," +
                        std::to_string(c.slot) + "," + std::to_string(c.target) + "," +
                        std::to_string(c.required) + "," + AWKnown(c.actual) + "," + AWKnown(c.satisfied);
                    if (version >= 2) row += std::string(",")+ObjectiveClass(q,c);
                }
                view.records["Q" + guid + ":" + std::to_string(q.id)] = std::move(row);
            }
        }
        return view;
    }

    class AWStreams
    {
        struct SynchTask
        {
            bool outgoing;
            AP::Request request;
            std::string holding;
            ObjectGuid targetSession; // stable roster identity; revalidated before use
        };
        struct SynchJob
        {
            std::uint64_t operation;
            std::vector<SynchTask> tasks;
            std::size_t next=0;
            bool waiting=false, nativeOffer=false;
            std::chrono::steady_clock::time_point expires, offerDeadline{};
        };
        struct Stream
        {
            std::string nonce;
            std::uint64_t epoch = 0, lastOperation = 0, lastBatch = 0, generation = 0;
            std::optional<AP::Request> batch;
            ObjectGuid party{};
            uint32 seq = 0, cooldown = 0, idle = 0;
            bool full = true, management=false, questManagement=false, synch=false, synchStatus=false, synchDetails=false, mesh=false;
            std::optional<SynchJob> synchJob;
            AP::HumanShare humanShare=AP::HumanShare::No;
            std::chrono::steady_clock::time_point presence{};
            unsigned version = 1;
            uint32 metadata = 0;
            bool resetRequired = false;
            AP::Instances instances;
            AP::Records published, target, scope;
            std::vector<std::string> frames;
            std::size_t cursor = 0;
            std::optional<AP::Request> request;
        };
        std::map<ObjectGuid, Stream> streams;
        std::uint64_t epochCounter = 0;
        ObjectGuid last{};
        struct PendingShare
        {
            ObjectGuid requester, source;
            std::uint64_t sourceEpoch;
            AP::Request request;
            std::chrono::steady_clock::time_point expires;
        };
        std::map<std::uint64_t,PendingShare> pendingShares;
        std::uint64_t ticketCounter=0;
        AP::HumanShare HumanPreference(Player* source) const
        {
            if (!Human(source)) return AP::HumanShare::No;
            auto it=streams.find(source->GetGUID());
            if (it==streams.end() || !it->second.questManagement || it->second.full ||
                it->second.resetRequired || it->second.party!=PartyIdentity(source) ||
                std::chrono::steady_clock::now()-it->second.presence>std::chrono::seconds(45))
                return AP::HumanShare::No;
            return it->second.humanShare;
        }
        char const* SharePermission(Player* receiver,Player* source) const
        {
            if (!Ready(source)) return "unavailable";
            if (source->GetSession()->IsHeadless()) return BotRequestPermission(receiver,source);
            return HumanPreference(source)==AP::HumanShare::No ? "sharing-disabled" : nullptr;
        }
        char const* MeshSourcePermission(Player* initiator,Player* source,Player* dest) const
        {
            if (!Ready(source)) return "unavailable";
            if (source==initiator) return nullptr;
            if (source->GetSession()->IsHeadless()) return BotRequestPermission(initiator,source);
            auto it=streams.find(source->GetGUID());
            if (it==streams.end() || !it->second.questManagement) return "no-addon";
            auto preference=HumanPreference(source);
            if (preference==AP::HumanShare::No) return "sharing-disabled";
            if (preference==AP::HumanShare::Ask && dest!=initiator && !it->second.mesh) return "no-addon";
            return nullptr;
        }
        char const* MeshEligibility(Player* initiator,Player* source,Player* dest,uint32 id) const
        {
            if (!Ready(dest)) return "unavailable";
            if (dest->GetQuestStatus(id)==QUEST_STATUS_REWARDED) return "completed";
            if (auto reason=RequestEligibility(dest,source,id,true,true))
            {
                if (std::string_view(reason)=="cannot-interact" && !dest->IsInMap(source)) return "different-map";
                if (std::string_view(reason)=="ineligible")
                    if (auto const* q=sObjectMgr->GetQuestTemplate(id))
                    {
                        if (!dest->SatisfyQuestClass(q,false)) return "class-restricted";
                        if (!dest->SatisfyQuestRace(q,false)) return "race-restricted";
                        if (!dest->SatisfyQuestLevel(q,false)) return "level-restricted";
                        if (!dest->SatisfyQuestPreviousQuest(q,false)) return "prerequisite";
                    }
                return reason;
            }
            if (!SynchQuestAllowed(id)) return "not-shareable";
            if (auto reason=MeshSourcePermission(initiator,source,dest)) return reason;
            if (dest!=initiator) return OutgoingPermission(dest);
            return nullptr;
        }
        AWView View(Player* receiver,Stream& s,uint32 metadata=0)
        {
            auto view=BuildAWView(receiver,s.version,metadata,s.management);
            if (!s.questManagement) return view;
            AP::Records eligibility;
            std::map<ObjectGuid,bool> outgoingAllowed,requestAllowed;
            for (auto& [key,value]:view.records)
            {
                if (key.starts_with("M"))
                {
                    auto* source=AbandonTarget(receiver,key.substr(1));
                    if (source) value=value.substr(0,value.rfind(',')+1)+std::to_string(AbandonStatus(receiver,source));
                }
                else if (key.starts_with("Q"))
                {
                    auto colon=key.find(':');
                    auto* source=AbandonTarget(receiver,key.substr(1,colon-1));
                    auto id=static_cast<uint32>(std::stoul(key.substr(colon+1)));
                    if (!RequestEligibility(receiver,source,id))
                    {
                        auto [it,inserted]=requestAllowed.try_emplace(source->GetGUID(),false);
                        if (inserted) it->second=!SharePermission(receiver,source);
                        if (it->second) eligibility["S"+key.substr(1)]="1";
                    }
                    if (s.synch && (s.synchStatus || SynchQuestAllowed(id)) && key.substr(1,colon-1)==AP::GuidText(receiver->GetGUID()))
                        if (auto* group=OrdinaryParty(receiver))
                            for (auto const& member:group->GetMemberSlots())
                            {
                                if (member.guid==receiver->GetGUID()) continue;
                                auto* dest=ObjectAccessor::FindPlayer(member.guid);
                                // Existing holdings are represented by the authoritative Q row.
                                // The extended Y row describes only missing holdings, never
                                // exposes any unrelated rewarded quest history.
                                bool ready=Ready(dest) && dest->GetGroup()==group;
                                if (ready && InLog(dest,id)) continue;
                                char const* reason=ready?RequestEligibility(dest,receiver,id,true):"unavailable";
                                if (!reason && !SynchQuestAllowed(id)) reason="not-shareable";
                                if (!reason)
                                {
                                    auto [it,inserted]=outgoingAllowed.try_emplace(member.guid,false);
                                    if (inserted) it->second=!OutgoingPermission(dest);
                                    if (!it->second) reason="policy-denied";
                                }
                                if (s.synchStatus && ready)
                                {
                                    if (dest->GetQuestStatus(id)==QUEST_STATUS_REWARDED)
                                        reason="completed";
                                    else if (reason && std::string_view(reason)=="ineligible")
                                    {
                                        if (auto const* quest=sObjectMgr->GetQuestTemplate(id))
                                        {
                                            if (s.synchDetails && !dest->SatisfyQuestClass(quest,false)) reason="class-restricted";
                                            else if (s.synchDetails && !dest->SatisfyQuestRace(quest,false)) reason="race-restricted";
                                            else if (s.synchDetails && !dest->SatisfyQuestLevel(quest,false)) reason="level-restricted";
                                            else if (!dest->SatisfyQuestPreviousQuest(quest,false)) reason="prerequisite";
                                        }
                                    }
                                    else if (s.synchDetails && reason && std::string_view(reason)=="cannot-interact" && !dest->IsInMap(receiver))
                                        reason="different-map";
                                }
                                if (!reason || s.synchStatus)
                                    eligibility["Y"+AP::GuidText(member.guid)+":"+std::to_string(id)]=reason?reason:"1";
                            }
                }
            }
            if (s.mesh)
                if (auto* group=OrdinaryParty(receiver))
                {
                    std::map<uint32,std::vector<Player*>> holders;
                    for (auto const& member:group->GetMemberSlots())
                    {
                        auto* source=ObjectAccessor::FindPlayer(member.guid);
                        if (!Ready(source) || source->GetGroup()!=group) continue;
                        auto prefix="Q"+AP::GuidText(member.guid)+":";
                        for (auto it=view.records.lower_bound(prefix);it!=view.records.end() && it->first.starts_with(prefix);++it)
                            holders[static_cast<uint32>(std::stoul(it->first.substr(prefix.size())))].push_back(source);
                    }
                    for (auto& [id,sources]:holders)
                    {
                        std::stable_partition(sources.begin(),sources.end(),[&](Player* p){return p==receiver;});
                        for (auto const& member:group->GetMemberSlots())
                        {
                            auto* dest=ObjectAccessor::FindPlayer(member.guid);
                            auto key="X"+AP::GuidText(member.guid)+":"+std::to_string(id);
                            if (view.records.contains("Q"+key.substr(1))) continue;
                            std::string value="unavailable";
                            if (Ready(dest) && dest->GetGroup()==group)
                                for (auto* source:sources)
                                {
                                    auto reason=MeshEligibility(receiver,source,dest,id);
                                    if (!reason) {value="from-"+AP::GuidText(source->GetGUID()); break;}
                                    if (value=="unavailable") value=reason;
                                }
                            eligibility[key]=std::move(value);
                        }
                    }
                }
            view.records.insert(eligibility.begin(),eligibility.end());
            return view;
        }
        void Result(Player* receiver,Stream& s,AP::Request const& req,char const* status)
        {
            if (req.synch)
            {
                SendAW(receiver,AP::WirePrefix(3)+"SYNCH_RESULT\t"+std::to_string(s.epoch)+"\t"+
                    std::to_string(req.operation)+"\t"+(req.mesh?"X":req.approved?"Y":"S")+req.targets.front().guid+":"+
                    std::to_string(req.quest)+"\t"+status);
                if (s.synchJob && s.synchJob->operation==req.operation && std::string_view(status)!="pending")
                    s.synchJob->waiting=false;
                return;
            }
            SendAW(receiver,AP::WirePrefix(s.version)+"OP_RESULT\t"+std::to_string(s.epoch)+"\t"+
                std::to_string(req.operation)+"\t"+std::to_string(req.quest)+"\t"+req.targets.front().guid+"\t"+status);
        }
        char const* ValidateQuestRequest(Player* receiver,Stream& s,AP::Request const& req,Player*& source)
        {
            DrainEvents();
            if (req.epoch!=s.epoch || req.nonce!=s.nonce || !s.questManagement ||
                s.resetRequired || s.generation!=metadataGeneration || s.party!=PartyIdentity(receiver)) return "stale-scope";
            if (s.full || !s.frames.empty()) return "busy";
            auto const& wanted=req.targets.front();
            source=AbandonTarget(receiver,wanted.guid);
            if (auto error=RequestEligibility(receiver,source,req.quest)) return error;
            if (auto error=SharePermission(receiver,source)) return error;
            auto live=BuildAWView(receiver,s.version,0,s.management);
            if (live.scope!=s.scope) return "stale-scope";
            auto key="Q"+wanted.guid+":"+std::to_string(req.quest);
            auto row=live.records.find(key);
            auto instance=s.instances.tracked.find(key);
            if (row==live.records.end() || instance==s.instances.tracked.end() || !s.published.contains(key) ||
                instance->second.changed || instance->second.token!=wanted.token ||
                instance->second.revision!=wanted.revision ||
                WithoutTimer(row->second)!=WithoutTimer(instance->second.value)) return "stale-instance";
            return nullptr;
        }
        char const* AcceptRequestedQuest(Player* receiver,Player* source,uint32 id,bool share=false,bool mesh=false)
        {
            if (auto error=RequestEligibility(receiver,source,id,share,mesh)) return error;
            auto const* quest=sObjectMgr->GetQuestTemplate(id);
            if (!source->CanShareQuest(id)) return "not-shareable";
            if (!receiver->CanAddQuest(quest,false)) return "capacity";
            // The pinned native accept handler accepts an actual player GUID,
            // even without a divider. Do not broadcast a push or set/clear a
            // divider. The requester approved this exact player/quest already.
            WorldPacket packet(CMSG_QUESTGIVER_ACCEPT_QUEST,16);
            packet << source->GetGUID() << uint32(id) << uint32(0);
            receiver->GetSession()->HandleQuestgiverAcceptQuestOpcode(packet);
            DrainEvents();
            return InLog(receiver,id) ? "accepted" : "native-rejected";
        }
        void ExecuteQuestRequest(Player* receiver,Stream& s,AP::Request const& req)
        {
            if (!s.questManagement || req.epoch!=s.epoch) {Result(receiver,s,req,"not-negotiated"); return;}
            if (!req.synch)
            {
                if (req.operation<=s.lastOperation || s.synchJob) {Result(receiver,s,req,s.synchJob?"busy":"replay"); return;}
                s.lastOperation=req.operation;
                if (std::chrono::steady_clock::now()-req.received>AP::OperationLifetime) {Result(receiver,s,req,"expired"); return;}
            }
            Player* source=nullptr;
            if (auto error=ValidateQuestRequest(receiver,s,req,source)) {Result(receiver,s,req,error); return;}
            for (auto const& [ticket,p]:pendingShares)
                if (p.requester==receiver->GetGUID() || p.source==receiver->GetGUID() || p.source==source->GetGUID() || p.requester==source->GetGUID())
                {Result(receiver,s,req,"busy"); return;}
            if (source->GetSession()->IsHeadless() || HumanPreference(source)==AP::HumanShare::Always)
            {Result(receiver,s,req,AcceptRequestedQuest(receiver,source,req.quest)); return;}
            auto& target=streams.at(source->GetGUID());
            // New unique server ticket; no client-supplied requester identity.
            auto ticket=++ticketCounter;
            pendingShares.emplace(ticket,PendingShare{receiver->GetGUID(),source->GetGUID(),target.epoch,req,
                std::chrono::steady_clock::now()+std::chrono::seconds(30)});
            Result(receiver,s,req,"pending");
            SendAW(source,AP::WirePrefix(3)+"SHARE_OFFER\t"+std::to_string(target.epoch)+"\t"+
                std::to_string(ticket)+"\t"+std::to_string(req.quest)+"\t"+AP::GuidText(receiver->GetGUID()));
        }
        void ExecuteShareReply(Player* holder,Stream& s,AP::Request const& reply)
        {
            auto it=pendingShares.find(reply.operation);
            if (it==pendingShares.end() || it->second.source!=holder->GetGUID() ||
                reply.epoch!=s.epoch || s.epoch!=it->second.sourceEpoch || !s.questManagement) return;
            auto p=std::move(it->second); pendingShares.erase(it);
            auto* requester=ObjectAccessor::FindPlayer(p.requester);
            auto stream=streams.find(p.requester);
            if (!Human(requester) || stream==streams.end() || stream->second.epoch!=p.request.epoch) return;
            auto& original=stream->second;
            if (p.request.synch && (!original.synchJob || original.synchJob->operation!=p.request.operation ||
                std::chrono::steady_clock::now()>original.synchJob->expires))
            {Result(requester,original,p.request,"expired"); return;}
            if (!reply.approved) {Result(requester,original,p.request,"declined"); return;}
            if (std::chrono::steady_clock::now()>p.expires) {Result(requester,original,p.request,"expired"); return;}
            if (p.request.mesh)
            {
                if (HumanPreference(holder)!=AP::HumanShare::Ask) {Result(requester,original,p.request,"stale-scope"); return;}
                ExecuteMesh(requester,original,p.request,true); return;
            }
            Player* source=nullptr;
            if (auto error=ValidateQuestRequest(requester,original,p.request,source)) {Result(requester,original,p.request,error); return;}
            if (source!=holder || HumanPreference(holder)!=AP::HumanShare::Ask)
            {Result(requester,original,p.request,"stale-scope"); return;}
            Result(requester,original,p.request,AcceptRequestedQuest(requester,source,p.request.quest));
        }
        void PruneShares()
        {
            for (auto it=pendingShares.begin();it!=pendingShares.end();)
            {
                auto const& p=it->second;
                auto a=streams.find(p.requester), b=streams.find(p.source);
                auto* requester=ObjectAccessor::FindPlayer(p.requester);
                auto* source=ObjectAccessor::FindPlayer(p.source);
                bool expired=std::chrono::steady_clock::now()>p.expires;
                bool requesterValid=Human(requester) && a!=streams.end() && a->second.epoch==p.request.epoch;
                if (expired || !requesterValid || !Human(source) || b==streams.end() ||
                    b->second.epoch!=p.sourceEpoch || a->second.resetRequired || b->second.resetRequired ||
                    !PartyIdentity(requester) || PartyIdentity(requester)!=PartyIdentity(source))
                {
                    if (requesterValid) Result(requester,a->second,p.request,expired?"expired":"stale-scope");
                    it=pendingShares.erase(it);
                }
                else ++it;
            }
        }
        void SynchDone(Player* receiver,Stream& s,std::uint64_t operation,char const* status)
        {
            SendAW(receiver,AP::WirePrefix(3)+"SYNCH_DONE\t"+std::to_string(s.epoch)+"\t"+
                std::to_string(operation)+"\t"+status);
        }
        void StartSynch(Player* receiver,Stream& s,AP::Request const& req)
        {
            auto reject=[&](char const* reason){SynchDone(receiver,s,req.operation,reason);};
            if (!s.synch || (req.mesh && !s.mesh) || req.epoch!=s.epoch || s.party!=PartyIdentity(receiver) || !s.party ||
                s.resetRequired || s.generation!=metadataGeneration) {reject("stale-scope"); return;}
            if (s.synchJob || s.full || !s.frames.empty()) {reject("busy"); return;}
            if (req.operation<=s.lastOperation) {reject("replay"); return;}
            s.lastOperation=req.operation;
            if (req.sequence!=s.seq || std::chrono::steady_clock::now()-req.received>AP::OperationLifetime)
            {reject("stale-plan"); return;}
            DrainEvents();
            auto live=BuildAWView(receiver,s.version,0,s.management);
            if (live.scope!=s.scope || s.resetRequired) {reject("stale-scope"); return;}
            std::vector<std::string> keys;
            for (auto const& [key,value]:s.published)
                if (req.mesh ? key.starts_with("X") && value.starts_with("from-") :
                    (key.starts_with("S") || key.starts_with("Y")) && value=="1") keys.push_back(key);
            if (keys.empty() || keys.size()>(req.mesh?500:200) || req.mask.size()!=(keys.size()+3)/4)
            {reject("invalid-selection"); return;}
            std::vector<SynchTask> tasks;
            std::set<uint32> requested;
            for (std::size_t i=0;i<req.mask.size()*4;++i)
            {
                auto ch=req.mask[i/4]; auto nibble=ch<='9'?ch-'0':ch-'a'+10;
                if (!(nibble & (1u<<(i%4)))) continue;
                if (i>=keys.size()) {reject("invalid-selection"); return;}
                auto const& key=keys[i];
                bool outgoing=req.mesh || key[0]=='Y'; auto colon=key.find(':');
                auto guid=key.substr(1,colon-1);
                uint32 id=static_cast<uint32>(std::stoul(key.substr(colon+1)));
                if (!SynchQuestAllowed(id)) {reject("not-shareable"); return;}
                if (!outgoing && !requested.insert(id).second) {reject("invalid-selection"); return;}
                auto* dest=AbandonTarget(receiver,guid);
                auto source=req.mesh?s.published.at(key).substr(5):outgoing?AP::GuidText(receiver->GetGUID()):guid;
                auto holder="Q"+source+":"+std::to_string(id);
                auto tracked=s.instances.tracked.find(holder);
                auto row=live.records.find(holder);
                if (!dest || tracked==s.instances.tracked.end() || row==live.records.end() ||
                    tracked->second.changed || WithoutTimer(row->second)!=WithoutTimer(tracked->second.value))
                {reject("stale-plan"); return;}
                AP::Request action=req;
                action.quest=id; action.approved=outgoing; action.synch=true; action.meshSource=req.mesh?source:"";
                action.targets={{guid,tracked->second.token,tracked->second.revision}};
                tasks.push_back({outgoing,std::move(action),holder,dest->GetGUID()});
            }
            if (tasks.empty()) {reject("invalid-selection"); return;}
            // Complete unattended transfers first. Native human offers are
            // serialized (one divider per recipient), but must never delay
            // unrelated bot acceptances or already-authorized requests.
            // A remote human holder's Ask consent remains necessary.
            auto priority=[&](SynchTask const& task)
            {
                auto const& action=task.request;
                auto const& guid=action.targets.front().guid;
                auto* dest=task.outgoing?AbandonTarget(receiver,guid):receiver;
                auto* source=action.mesh?AbandonTarget(receiver,action.meshSource):
                    task.outgoing?receiver:AbandonTarget(receiver,guid);
                if (dest!=receiver && Human(dest)) return 2;
                if (source!=receiver && Human(source) && HumanPreference(source)==AP::HumanShare::Ask) return 1;
                return 0;
            };
            std::stable_sort(tasks.begin(),tasks.end(),[&](auto const& a,auto const& b){
                auto pa=priority(a),pb=priority(b);
                if (pa!=pb) return pa<pb;
                if (a.outgoing!=b.outgoing) return a.outgoing>b.outgoing;
                auto const* qa=sObjectMgr->GetQuestTemplate(a.request.quest);
                auto const* qb=sObjectMgr->GetQuestTemplate(b.request.quest);
                if (qa->GetQuestLevel()!=qb->GetQuestLevel()) return qa->GetQuestLevel()<qb->GetQuestLevel();
                if (qa->GetTitle()!=qb->GetTitle()) return qa->GetTitle()<qb->GetTitle();
                return a.request.quest<b.request.quest;
            });
            s.synchJob=SynchJob{req.operation,std::move(tasks),0,false,false,
                std::chrono::steady_clock::now()+std::chrono::minutes(5)};
        }
        void ExecuteMesh(Player* initiator,Stream& s,AP::Request const& req,bool consent=false)
        {
            DrainEvents();
            auto* source=AbandonTarget(initiator,req.meshSource);
            auto* dest=AbandonTarget(initiator,req.targets.front().guid);
            auto key="Q"+req.meshSource+":"+std::to_string(req.quest);
            auto tracked=s.instances.tracked.find(key);
            if (!source || !dest || !s.synchJob || s.synchJob->operation!=req.operation ||
                s.resetRequired || s.party!=PartyIdentity(initiator) || s.generation!=metadataGeneration ||
                tracked==s.instances.tracked.end() || tracked->second.changed ||
                tracked->second.token!=req.targets.front().token || !InLog(source,req.quest))
            {Result(initiator,s,req,"stale-instance"); return;}
            if (auto error=MeshEligibility(initiator,source,dest,req.quest))
            {Result(initiator,s,req,error); return;}
            if (source!=initiator && Human(source) && HumanPreference(source)==AP::HumanShare::Ask && !consent)
            {
                for (auto const& [ticket,p]:pendingShares)
                    if (p.source==source->GetGUID() || p.requester==initiator->GetGUID() || p.source==initiator->GetGUID())
                    {Result(initiator,s,req,"busy"); return;}
                auto& stream=streams.at(source->GetGUID());
                auto ticket=++ticketCounter;
                pendingShares.emplace(ticket,PendingShare{initiator->GetGUID(),source->GetGUID(),stream.epoch,req,
                    std::chrono::steady_clock::now()+std::chrono::seconds(30)});
                Result(initiator,s,req,"pending");
                SendAW(source,AP::WirePrefix(3)+(dest==initiator?"SHARE_OFFER\t":"MESH_OFFER\t")+std::to_string(stream.epoch)+"\t"+
                    std::to_string(ticket)+"\t"+std::to_string(req.quest)+"\t"+AP::GuidText(dest->GetGUID()));
                return;
            }
            if (dest==initiator || dest->GetSession()->IsHeadless())
            {
                auto status=AcceptRequestedQuest(dest,source,req.quest,true,true);
                if (dest!=initiator) AWQuestie::BotFeedback::ShareResult(dest,initiator,req.quest,status);
                Result(initiator,s,req,status); return;
            }
            auto const* quest=sObjectMgr->GetQuestTemplate(req.quest);
            if (!source->CanShareQuest(req.quest) || !dest->CanAddQuest(quest,false))
            {Result(initiator,s,req,"not-shareable"); return;}
            source->SendPushToPartyResponse(dest,QUEST_PARTY_MSG_SHARING_QUEST);
            dest->SetDivider(source->GetGUID());
            dest->PlayerTalkClass->SendQuestGiverQuestDetails(quest,dest->GetGUID(),true);
            s.synchJob->nativeOffer=true;
            s.synchJob->offerDeadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            Result(initiator,s,req,"pending");
        }
        void ProcessSynch(Player* receiver,Stream& s,std::size_t& budget)
        {
            if (!s.synchJob || !budget) return;
            auto& job=*s.synchJob;
            auto now=std::chrono::steady_clock::now();
            if (now>job.expires || s.resetRequired || s.party!=PartyIdentity(receiver))
            {
                // Retire any queued consent ticket without performing it.
                for (auto it=pendingShares.begin();it!=pendingShares.end();)
                    if (it->second.requester==receiver->GetGUID() && it->second.request.synch && it->second.request.operation==job.operation)
                        it=pendingShares.erase(it);
                    else ++it;
                SynchDone(receiver,s,job.operation,now>job.expires?"expired":"stale-scope");
                s.synchJob.reset(); --budget; return;
            }
            if (job.nativeOffer)
            {
                auto const& task=job.tasks[job.next-1];
                auto* dest=AbandonTarget(receiver,task.request.targets.front().guid);
                char const* status=nullptr;
                if (!Ready(dest)) status="unavailable";
                else if (InLog(dest,task.request.quest)) status="accepted";
                else if (AP::GuidText(dest->GetDivider())!=(task.request.mesh?task.request.meshSource:AP::GuidText(receiver->GetGUID()))) status="declined";
                else if (now>job.offerDeadline) status="unanswered";
                if (!status) return;
                job.nativeOffer=false; Result(receiver,s,task.request,status); --budget;
            }
            if (job.waiting || s.full || !s.frames.empty()) return;
            for (unsigned count=0;count<8 && budget && job.next<job.tasks.size() && !job.waiting;++count)
            {
                auto const& task=job.tasks[job.next++];
                auto const& req=task.request;
                --budget;
                job.waiting=true;
                if (!SynchQuestAllowed(req.quest)) {Result(receiver,s,req,"not-shareable"); continue;}
                if (req.mesh) {ExecuteMesh(receiver,s,req); continue;}
                if (!task.outgoing) {ExecuteQuestRequest(receiver,s,req); continue;}
                DrainEvents();
                auto tracked=s.instances.tracked.find(task.holding);
                auto* dest=AbandonTarget(receiver,req.targets.front().guid);
                if (!dest || dest->GetGUID()!=task.targetSession || s.resetRequired ||
                    s.party!=PartyIdentity(receiver) ||
                    tracked==s.instances.tracked.end() || tracked->second.changed ||
                    tracked->second.token!=req.targets.front().token || !InLog(receiver,req.quest))
                {Result(receiver,s,req,"stale-instance"); continue;}
                auto finishShare=[&](char const* status)
                {
                    AWQuestie::BotFeedback::ShareResult(dest,receiver,req.quest,status);
                    Result(receiver,s,req,status);
                };
                if (auto error=RequestEligibility(dest,receiver,req.quest,true)) {finishShare(error); continue;}
                if (auto error=OutgoingPermission(dest)) {finishShare(error); continue;}
                if (dest->GetSession()->IsHeadless())
                {finishShare(AcceptRequestedQuest(dest,receiver,req.quest,true)); continue;}
                auto const* quest=sObjectMgr->GetQuestTemplate(req.quest);
                if (!receiver->CanShareQuest(req.quest) || !dest->CanAddQuest(quest,false))
                {Result(receiver,s,req,"not-shareable"); continue;}
                // Target one human with an ordinary native offer. Never
                // auto-accept for them or overwrite/clear a native divider.
                receiver->SendPushToPartyResponse(dest,QUEST_PARTY_MSG_SHARING_QUEST);
                dest->SetDivider(receiver->GetGUID());
                dest->PlayerTalkClass->SendQuestGiverQuestDetails(quest,dest->GetGUID(),true);
                job.nativeOffer=true; job.offerDeadline=now+std::chrono::seconds(30);
                Result(receiver,s,req,"pending");
            }
            if (job.next==job.tasks.size() && !job.waiting && budget)
            {SynchDone(receiver,s,job.operation,"done"); s.synchJob.reset(); --budget;}
        }
        void Reset(Player* player, Stream& s)
        {
            s.epoch = ++epochCounter;
            s.lastOperation=0;
            s.synchJob.reset();
            s.lastBatch=0;
            s.batch.reset();
            s.generation=metadataGeneration;
            s.party=PartyIdentity(player);
            s.seq = 0;
            s.full = true;
            s.published.clear();
            s.target.clear();
            s.scope.clear();
            s.frames.clear();
            s.cursor = 0;
            s.idle = 0;
            s.instances = {};
            s.metadata = 0;
            s.resetRequired = false;
            SendAW(player, AP::WirePrefix(s.version)+"WELCOME\t" + s.nonce + "\t" + std::to_string(s.epoch)
                +(s.version==3 ? "\t"+std::to_string(s.generation)+(s.mesh?"\tSYNCH_MESH":s.synchDetails?"\tSYNCH_DETAILS":s.synchStatus?"\tSYNCH_STATUS":s.synch?"\tSYNCH":"") : ""));
        }
        // One logical request, independent per-quest frames. No delay between
        // records, no retry of already delivered rows. Scope is rechecked
        // on the world thread before any record is emitted.
        void SendMetadataBatch(Player* receiver, Stream& s, AP::Request const& req)
        {
            auto key=std::to_string(s.epoch)+"\t"+std::to_string(req.operation);
            auto emit=[&](std::string const& message)
            {
                auto wire=AP::WirePrefix(3)+message;
                ++batchMessages;
                batchWireBytes+=wire.size();
                SendAW(receiver,wire);
            };
            if (req.epoch!=s.epoch || req.operation<=s.lastBatch)
            {
                emit("META_ERROR\t"+key+"\tstale");
                return;
            }
            s.lastBatch=req.operation;
            ++batchRequests;
            std::map<uint32,AWQuestie::QuestState> held;
            std::set<uint32> own;
            for (auto const& member:CollectCatalogue(receiver))
                if (member.state)
                    for (auto const& q:member.state->quests)
                    {
                        held.try_emplace(q.id,q);
                        if (member.guid==receiver->GetGUID()) own.insert(q.id);
                    }
            std::vector<uint32> ids=req.ids;
            if (req.partyOnly)
                for (auto const& [id,q]:held)
                    if (!own.contains(id)) ids.push_back(id);
            emit("META_BEGIN\t"+key+"\t"+std::to_string(s.generation)+"\t"+std::to_string(ids.size()));
            int locale=receiver->GetSession()->GetSessionDbLocaleIndex();
            for (auto id:ids)
            {
                auto record=held.find(id);
                auto row=record==held.end() ? std::string{} : QuestMetadata(record->second,locale);
                auto status=record==held.end() ? "denied" : row.empty() ? "unavailable" : "ok";
                auto entry=key+"\t"+std::to_string(id)+"\t";
                auto count=(row.size()+AP::ChunkSize-1)/AP::ChunkSize;
                emit("META_ROW\t"+entry+status+"\t"+std::to_string(count));
                for (std::size_t i=0;i<count;++i)
                    emit("META_CHUNK\t"+entry+std::to_string(i+1)+"\t"+row.substr(i*AP::ChunkSize,AP::ChunkSize));
                emit("META_END\t"+entry+std::to_string(count));
                ++batchRecords;
            }
            emit("META_DONE\t"+key+"\t"+std::to_string(ids.size()));
        }

        void DrainEvents()
        {
            auto [events,lostEvents]=AP::EventInbox<ObjectGuid>::Take();
            for (auto& [guid,stream]:streams)
            {
                if (stream.version<2) continue;
                if (lostEvents) stream.resetRequired=true;
                for (auto const& event:events)
                {
                    if (event.kind==AP::QuestEvent::SessionChanged)
                    {
                        if (event.guid==guid || stream.scope.contains("M"+AP::GuidText(event.guid)))
                            stream.resetRequired=true;
                    }
                    else stream.instances.Note("Q"+AP::GuidText(event.guid)+":"+std::to_string(event.quest),event.kind);
                }
            }
        }
        char const* RemoveOne(Player* receiver,Stream& s,AP::Request const& req,AP::AbandonTarget const& wanted)
        {
            // Revalidate separately for each explicit target, including after
            // the previous target's native hooks execute.
            DrainEvents();
            if (s.resetRequired || (s.version==3 && s.generation!=metadataGeneration) || s.party!=PartyIdentity(receiver)) return "stale-scope";
            auto* target=AbandonTarget(receiver,wanted.guid);
            if (auto error=AbandonPermission(receiver,target,AbandonPolicy())) return error;
            if (!InLog(target,req.quest)) return "not-held";
            auto live=BuildAWView(receiver,s.version,0,s.management);
            if (live.scope!=s.scope) return "stale-scope";
            auto key="Q"+wanted.guid+":"+std::to_string(req.quest);
            auto row=live.records.find(key);
            auto instance=s.instances.tracked.find(key);
            if (row==live.records.end() || instance==s.instances.tracked.end() || !s.published.contains(key) ||
                instance->second.changed || instance->second.token!=wanted.token ||
                instance->second.revision!=wanted.revision ||
                WithoutTimer(row->second)!=WithoutTimer(instance->second.value))
                return "stale-instance";
#if AWQ_PLAYERBOTS_API
            // Find a unique live slot; don't trust a slot index from a client.
            std::optional<uint8> slot;
            for (uint8 i=0;i<MAX_QUEST_LOG_SIZE;++i)
                if (target->GetQuestSlotQuestId(i)==req.quest)
                {
                    if (slot) return "invalid-state";
                    slot=i;
                }
            auto const& statuses=target->getQuestStatusMap();
            if (!slot || !sObjectMgr->GetQuestTemplate(req.quest) || !statuses.contains(req.quest))
                return "invalid-state";
            auto status=statuses.at(req.quest).Status;
            if (status!=QUEST_STATUS_INCOMPLETE && status!=QUEST_STATUS_COMPLETE && status!=QUEST_STATUS_FAILED)
                return "invalid-state";
            // All native cleanup, inventory restrictions and quest hooks are
            // handled by the core, including timed and quest-bonded items.
            WorldPacket packet(CMSG_QUESTLOG_REMOVE_QUEST,1);
            packet << uint8(*slot);
            WorldPackets::Quest::QuestLogRemoveQuest native(std::move(packet));
            native.Read();
            target->GetSession()->HandleQuestLogRemoveQuest(native);
            bool removed=!InLog(target,req.quest) && !target->getQuestStatusMap().contains(req.quest);
            // The native handler queues OnPlayerQuestAbandon. Distribute it
            // immediately, so another viewer's request in the same world poll
            // cannot match a pre-removal instance.
            DrainEvents();
            if (removed)
                LOG_INFO("module","QFA.7 abandon: requester={} target={} quest={} result=abandoned",
                    AP::GuidText(receiver->GetGUID()),wanted.guid,req.quest);
            return removed ? "abandoned" : "native-rejected";
#else
            return "unavailable-api";
#endif
        }
        void ExecuteAbandon(Player* receiver,Stream& s,AP::Request const& req)
        {
            char const* common=nullptr;
            if (req.epoch!=s.epoch || req.nonce!=s.nonce || s.version<2) common="stale-epoch";
            else if (!s.management) common="not-negotiated";
            else if (s.synchJob) common="busy";
            else if (req.operation<=s.lastOperation) common="replay";
            else
            {
                // Consume the ID even for rejected requests. Never replay a
                // partially successful batch/failed native operation.
                s.lastOperation=req.operation;
                if (std::chrono::steady_clock::now()-req.received>AP::OperationLifetime) common="expired";
                else if (s.full || !s.frames.empty()) common="busy";
                else if (s.resetRequired || s.party!=PartyIdentity(receiver)) common="stale-scope";
            }
            for (auto const& target:req.targets)
            {
                auto result=common ? common : RemoveOne(receiver,s,req,target);
                if (std::string_view(result)=="abandoned" &&
                    AWQuestie::BotFeedback::AbandonResult(AbandonTarget(receiver,target.guid),receiver,req.quest) && s.version>=3)
                    SendAW(receiver,AP::WirePrefix(s.version)+"OP_FEEDBACK\t"+std::to_string(s.epoch)+"\t"+
                        std::to_string(req.operation)+"\t"+std::to_string(req.quest)+"\t"+target.guid+"\twhispered");
                SendAW(receiver,AP::WirePrefix(s.version)+"OP_RESULT\t"+std::to_string(s.epoch)+"\t"+
                    std::to_string(req.operation)+"\t"+std::to_string(req.quest)+"\t"+target.guid+"\t"+result);
            }
        }
    public:
        void Poll()
        {
            auto [requests, logins] = AP::Inbox<ObjectGuid>::Take();
            DrainEvents();
            for (auto guid : logins) streams.erase(guid);
            if (requests.empty() && streams.empty()) return;
            bool channel = sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL);
            bool active = AWProtocolEnabled() && channel;
            std::map<ObjectGuid, Player*> online;
            for (auto const& [account, session] : sWorldSessionMgr->GetAllSessions())
                if (session && Human(session->GetPlayer()))
                    online.emplace(session->GetPlayer()->GetGUID(), session->GetPlayer());
            for (auto it = streams.begin(); it != streams.end(); )
                if (!active || !online.contains(it->first))
                {
                    if (channel && online.contains(it->first))
                        SendAW(online.at(it->first), AP::WirePrefix(it->second.version)+"DISABLED\t" + std::to_string(it->second.epoch));
                    it = streams.erase(it);
                }
                else ++it;
            PruneShares();
            if (!active) return;
            for (auto& [guid, req] : requests)
            {
                if (!online.contains(guid)) continue;
                auto it = streams.find(guid);
                if (it == streams.end())
                {
                    if (req.type != AP::RequestType::Hello || streams.size() >= AP::MaxClients) continue;
                    it = streams.try_emplace(guid).first;
                }
                if (req.type != AP::RequestType::Hello &&
                    (req.nonce != it->second.nonce || req.version != it->second.version)) continue;
                if (req.type==AP::RequestType::Presence)
                {
                    if (it->second.questManagement && req.epoch==it->second.epoch)
                        it->second.presence=std::chrono::steady_clock::now();
                    continue;
                }
                auto const& waiting=it->second.request;
                if (waiting && AP::KeepPending(*waiting,req)) continue;
                it->second.request = std::move(req);
            }
            // Round-robin global and per-recipient budgets. Only value data is
            // retained; every recipient and its scope are revalidated per poll.
            std::size_t budget = 256;
            std::vector<ObjectGuid> order;
            for (auto it = streams.upper_bound(last); it != streams.end(); ++it) order.push_back(it->first);
            for (auto it = streams.begin(); it != streams.upper_bound(last); ++it) order.push_back(it->first);
            for (auto guid : order)
            {
                if (!budget) break;
                last = guid;
                auto& s = streams.at(guid);
                auto* receiver = online.at(guid);
                if (s.cooldown) --s.cooldown;
                if (s.request && (!s.cooldown || s.request->type==AP::RequestType::MetaBatch) &&
                    (s.request->type!=AP::RequestType::Abandon || budget>=s.request->targets.size()))
                {
                    auto req = std::move(*s.request);
                    s.request.reset();
                    if (req.type!=AP::RequestType::MetaBatch) s.cooldown = 2;
                    if (req.type==AP::RequestType::Abandon)
                    {
                        ExecuteAbandon(receiver,s,req);
                        budget-=req.targets.size();
                    }
                    else if (req.type==AP::RequestType::QuestRequest)
                    { ExecuteQuestRequest(receiver,s,req); --budget; }
                    else if (req.type==AP::RequestType::Synch)
                    { StartSynch(receiver,s,req); --budget; }
                    else if (req.type==AP::RequestType::ShareReply)
                    { ExecuteShareReply(receiver,s,req); --budget; }
                    else if (req.type == AP::RequestType::Policy)
                    {
                        namespace Share=AWQuestie::Sharing;
                        auto realm=Share::Parse(sConfigMgr->GetOption<std::string>("AWQuestieForAll.BotsAutoAcceptQuests","strategy"));
                        char const* status="disabled";
                        if (realm && *realm!=Share::Mode::Default &&
                            sConfigMgr->GetOption<bool>("AWQuestieForAll.AllowQuestSharePolicyOverride",true))
                            status=Share::Preferences<ObjectGuid>::Set(guid,req.policy)?"ok":"capacity";
                        // Session owner only. No bot/target GUID from client.
                        SendAW(receiver,AP::WirePrefix(s.version)+"POLICY\t"+std::to_string(s.epoch)+"\t"+
                            Share::Name(req.policy)+"\t"+status);
                        --budget;
                    }
                    else if (req.type == AP::RequestType::MetaBatch)
                    {
                        // One outstanding batch per client; catalogue and
                        // session scope are checked before it is dispatched.
                        s.batch=std::move(req);
                    }
                    else if (req.type == AP::RequestType::Meta)
                    {
                        // Defer while a previous transaction is in flight;
                        // authorization is checked against live catalogue below.
                        s.metadata = req.quest;
                    }
                    else
                    {
                        if (req.type==AP::RequestType::Hello)
                        {
                            s.management=req.management; s.questManagement=req.questManagement; s.synch=req.synch; s.synchStatus=req.synchStatus; s.synchDetails=req.synchDetails; s.mesh=req.mesh;
                            s.humanShare=req.humanShare;
                            s.presence=std::chrono::steady_clock::now();
                        }
                        s.nonce = req.nonce;
                        s.version = req.version;
                        Reset(receiver, s);
                        --budget;
                    }
                }
                if (!s.epoch || !budget) continue;
                auto view = View(receiver,s,s.metadata);
                if (s.resetRequired || (s.version==3 && s.generation!=metadataGeneration) || s.party!=PartyIdentity(receiver) || (!s.scope.empty() && view.scope != s.scope))
                {
                    // Never continue queued packets for a changed roster or
                    // readiness scope. New epoch invalidates the old view.
                    Reset(receiver, s);
                    view = View(receiver,s);
                    --budget;
                }
                s.scope = view.scope;
                if (!budget) continue;
                if (s.synchJob)
                {
                    ProcessSynch(receiver,s,budget);
                    if (!budget) continue;
                    // Native actions can change the catalogue in this same poll.
                    view=View(receiver,s,s.metadata);
                }
                if (s.frames.empty())
                {
                    if (s.version >= 2)
                    {
                        if (s.metadata && (!view.metaEligible || !view.records.contains("T"+std::to_string(s.metadata))))
                        {
                            SendAW(receiver, AP::WirePrefix(s.version)+"META_DENIED\t"+std::to_string(s.epoch)+"\t"+std::to_string(s.metadata));
                            s.metadata = 0;
                            --budget;
                            if (!budget) continue;
                        }
                        s.instances.Enrich(view.records);
                    }
                    auto payload = AP::Serialize(view.records, s.published, s.full);
                    if (!payload)
                    {
                        SendAW(receiver, AP::WirePrefix(s.version)+"ERROR\t" + std::to_string(s.epoch) + "\tOVERSIZE");
                        streams.erase(guid);
                        --budget;
                        continue;
                    }
                    if (s.full || !payload->empty())
                    {
                        s.frames = AP::Frame(*payload, s.epoch, ++s.seq, s.full, s.version);
                        s.cursor = 0;
                        s.target = std::move(view.records);
                    }
                }
                if (!s.frames.empty())
                {
                    auto count = std::min<std::size_t>({32, budget, s.frames.size()-s.cursor});
                    for (std::size_t i = 0; i < count; ++i)
                        SendAW(receiver, s.frames[s.cursor++]);
                    budget -= count;
                    s.idle = 0;
                    if (s.cursor == s.frames.size())
                    {
                        s.published = std::move(s.target);
                        s.frames.clear();
                        s.full = false;
                    }
                }
                else if (++s.idle >= 10)
                {
                    SendAW(receiver, AP::WirePrefix(s.version)+"HEARTBEAT\t" + std::to_string(s.epoch) + "\t" + std::to_string(s.seq));
                    --budget;
                    s.idle = 0;
                }
                if (s.batch)
                {
                    auto request=std::move(*s.batch);
                    s.batch.reset();
                    // No additional application-level budget for an ordinary
                    // batch; progress frames above retain their native order.
                    SendMetadataBatch(receiver,s,request);
                }
            }
        }
    };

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
        bool cache = false, clearCache = false;
    };

    std::mutex inspectMutex;
    std::map<ObjectGuid, InspectRequest> pendingInspections;

    void RequestInspect(ObjectGuid receiver, ObjectGuid bot, uint32 quest, bool native = false, bool catalogue = false)
    {
        std::lock_guard<std::mutex> guard(inspectMutex);
        pendingInspections.insert_or_assign(receiver, InspectRequest{bot, quest, native, catalogue});
    }

    void RequestCacheInspect(ObjectGuid receiver, bool clear=false)
    {
        std::lock_guard<std::mutex> guard(inspectMutex);
        pendingInspections.insert_or_assign(receiver, InspectRequest{{},0,false,false,true,clear});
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
            if (request.cache)
            {
                if (request.clearCache)
                {
                    metadataCache.Clear();
                    ++metadataGeneration;
                }
                auto const& stats=metadataCache.Stats();
                trace.PSendSysMessage("QFA.9a metadata cache: entries={} payload-bytes={} hits={} misses={} evictions={} expired={} invalidations={}",
                    metadataCache.Size(),metadataCache.PayloadBytes(),stats.hits,stats.misses,
                    stats.evictions,stats.expired,stats.invalidations);
                trace.PSendSysMessage("QFA.9b settings: size={} expiry={}s generation={} batch-requests={} records={} messages={} wire-bytes={}",
                    metadataCache.Capacity(),std::chrono::duration_cast<std::chrono::seconds>(metadataCache.ExpireAfter()).count(),
                    metadataGeneration,batchRequests,batchRecords,batchMessages,batchWireBytes);
                continue;
            }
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
            PLAYERHOOK_CAN_PLAYER_USE_GROUP_CHAT, PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT,
            PLAYERHOOK_ON_PLAYER_QUEST_ACCEPT, PLAYERHOOK_ON_PLAYER_COMPLETE_QUEST,
            PLAYERHOOK_ON_QUEST_ABANDON }) {}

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

        void Observe(Player* player, uint32 quest, AP::QuestEvent kind)
        {
            if (player && quest && AWProtocolEnabled())
                AP::EventInbox<ObjectGuid>::Push(player->GetGUID(), quest, kind);
        }

        void OnPlayerQuestAccept(Player* player, Quest const* quest) override
        { if (quest) Observe(player, quest->GetQuestId(), AP::QuestEvent::Accepted); }
        void OnPlayerCompleteQuest(Player* player, Quest const* quest) override
        { if (quest) Observe(player, quest->GetQuestId(), AP::QuestEvent::Rewarded); }
        void OnPlayerQuestAbandon(Player* player, uint32 quest) override
        { Observe(player, quest, AP::QuestEvent::Abandoned); }

        void OnPlayerLogout(Player* player) override
        {
            if (player && AWProtocolEnabled())
                AP::EventInbox<ObjectGuid>::Push(player->GetGUID(),0,AP::QuestEvent::SessionChanged);
            if (player && player->GetSession() && !player->GetSession()->IsHeadless())
                AP::Inbox<ObjectGuid>::Login(player->GetGUID());
        }
        void OnPlayerLogin(Player* player) override
        {
            if (player && AWProtocolEnabled())
                AP::EventInbox<ObjectGuid>::Push(player->GetGUID(),0,AP::QuestEvent::SessionChanged);
            if (player && player->GetSession() && !player->GetSession()->IsHeadless())
                AP::Inbox<ObjectGuid>::Login(player->GetGUID());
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
            metadataInvalidation.store(true);
            auto [count,expiry]=CacheSettings();
            LOG_INFO("module", "AWQuestieForAll QFA.9b v1.0 {} - AWQP v3 batch metadata, cache size={} expiry={}s",
                reload ? "reloaded" : "initialised",count,expiry.count());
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
            LOG_INFO("module", "AWQuestieForAll QFA.5a v1.0 {} - AWQP read-only catalogue {}",
                reload ? "reloaded" : "initialised", AWProtocolEnabled() ? "enabled" : "disabled");
            LOG_INFO("module", "AWQuestieForAll QFA.5b v1.0 {} - AWQP v2 metadata and observed lifecycle",
                reload ? "reloaded" : "initialised");
            LOG_INFO("module", "AWQuestieForAll QFA.7 v1.0 {} - bot quest abandonment policy={} Playerbots API={} AWQP={}",
                reload ? "reloaded" : "initialised",Abandon::Name(AbandonPolicy()),bool(AWQ_PLAYERBOTS_API),AWProtocolEnabled());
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
            if (metadataInvalidation.exchange(false))
            {
                auto [count,expiry]=CacheSettings();
                metadataCache.Configure(count,expiry);
                ++metadataGeneration;
            }
            RunInspections();
            awStreams.Poll();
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
        AWStreams awStreams;
        std::map<ObjectGuid, Recipient> recipients;
    };

    class AWQuestieCommands final : public CommandScript
    {
    public:
        AWQuestieCommands() : CommandScript("AWQuestieCommands") { }

        ChatCommandTable GetCommands() const override
        {
            static ChatCommandTable cacheActions =
            {
                { "", CacheStatus, SEC_GAMEMASTER, Console::No },
                { "clear", CacheClear, SEC_GAMEMASTER, Console::No }
            };
            static ChatCommandTable actions =
            {
                { "list",   List,   SEC_GAMEMASTER, Console::No },
                { "inspect", Inspect, SEC_GAMEMASTER, Console::No },
                { "state", NativeState, SEC_GAMEMASTER, Console::No },
                { "catalogue", Catalogue, SEC_GAMEMASTER, Console::No },
                { "cache", cacheActions },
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

        static bool CacheStatus(ChatHandler* handler)
        {
            auto* receiver = NativeReceiver(handler);
            if (!receiver) return true;
            RequestCacheInspect(receiver->GetGUID());
            handler->SendSysMessage("QFA.9a metadata cache inspection queued.");
            return true;
        }

        static bool CacheClear(ChatHandler* handler)
        {
            auto* receiver=NativeReceiver(handler);
            if (!receiver) return true;
            RequestCacheInspect(receiver->GetGUID(),true);
            handler->SendSysMessage("QFA.9b metadata cache clear queued.");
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
