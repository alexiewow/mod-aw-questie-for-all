#include "AWQuestieWire.h"
#include "AWQuestieSync.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "Config.h"
#include "Group.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include <mutex>
#include <set>
#include <vector>
// The diagnostic-only module can still be built without Playerbots. Automatic
// synchronisation must fail closed unless the real manager API is available.
#if __has_include("PlayerbotMgr.h")
#include "PlayerbotMgr.h"
#define AWQP_HAS_PLAYERBOTS 1
#else
#define AWQP_HAS_PLAYERBOTS 0
#endif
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
        return sConfigMgr->GetOption<bool>("AWQuestiePlayerbots.Enabled", false);
    }

    bool AutoConfigured()
    {
        return Enabled() && sConfigMgr->GetOption<bool>("AWQuestiePlayerbots.AutoSync", false);
    }

    bool AutoEnabled()
    {
        return AWQP_HAS_PLAYERBOTS && AutoConfigured();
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

    using Sync = AWQuestie::SyncState<ObjectGuid>;

    bool Ready(Player* player)
    {
        return player && player->GetSession() && player->IsInWorld() &&
            !player->GetSession()->PlayerLoading() && !player->GetSession()->PlayerLogout();
    }

    bool Human(Player* player)
    {
        return Ready(player) && !player->GetSession()->IsHeadless();
    }

#if AWQP_HAS_PLAYERBOTS
    // QP.4 adds exactly one counted item objective. Preserve the real template
    // slot (it need not be zero). Mixed/multiple objectives require their
    // client-visible objective-index mapping, which is a separate stage.
    uint8 SingleItemSlot(Quest const* quest)
    {
        if (!quest)
            return QUEST_ITEM_OBJECTIVES_COUNT;
        for (uint8 i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
            if (quest->RequiredNpcOrGo[i] || quest->RequiredNpcOrGoCount[i])
                return QUEST_ITEM_OBJECTIVES_COUNT;
        uint8 slot = QUEST_ITEM_OBJECTIVES_COUNT;
        for (uint8 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
        {
            if (!quest->RequiredItemId[i] && !quest->RequiredItemCount[i])
                continue;
            if (slot != QUEST_ITEM_OBJECTIVES_COUNT || !quest->RequiredItemId[i] || !quest->RequiredItemCount[i])
                return QUEST_ITEM_OBJECTIVES_COUNT;
            slot = i;
        }
        return slot;
    }

    // Do not classify bots by account name, guild, or headless alone.
    // A player's manager owns bots explicitly added by that player; autonomous
    // random bots are held by RandomPlayerbotMgr instead. All human party
    // members (not just the bot owner) can receive these quest updates.
    Sync::Objectives Collect(Player* receiver, ChatHandler* trace = nullptr,
        ObjectGuid inspectBot = {}, uint32 inspectQuest = 0)
    {
        Sync::Objectives desired;
        Group* group = receiver->GetGroup();
        if (trace)
            trace->PSendSysMessage("QP.4 group: exists={} receiver-member={} bot-member={} raid={} BG={} BF={}",
                bool(group), group && group->IsMember(receiver->GetGUID()), group && group->IsMember(inspectBot),
                group && group->isRaidGroup(), group && group->isBGGroup(), group && group->isBFGroup());
        if (!group || !group->IsMember(receiver->GetGUID()) ||
            group->isRaidGroup() || group->isBGGroup() || group->isBFGroup())
            return desired;

        std::vector<PlayerbotMgr*> owners;
        for (auto const& member : group->GetMemberSlots())
            if (Player* player = ObjectAccessor::FindPlayer(member.guid);
                Human(player) && player->GetGroup() == group)
                if (PlayerbotMgr* mgr = sPlayerbotsMgr.GetPlayerbotMgr(player))
                    owners.push_back(mgr);

        if (trace)
            trace->PSendSysMessage("QP.4 party human managers: {}", owners.size());

        for (auto const& member : group->GetMemberSlots())
        {
            Player* bot = ObjectAccessor::FindPlayer(member.guid);
            bool inspecting = trace && member.guid == inspectBot;
            if (inspecting)
            {
                WorldSession* session = bot ? bot->GetSession() : nullptr;
                trace->PSendSysMessage("QP.4 bot: found={} session={} in-world={} loading={} logout={} headless={} same-group={}",
                    bool(bot), bool(session), bot && bot->IsInWorld(), session && session->PlayerLoading(),
                    session && session->PlayerLogout(), session && session->IsHeadless(), bot && bot->GetGroup() == group);
            }
            if (!Ready(bot) || !bot->GetSession()->IsHeadless() || bot->GetGroup() != group)
                continue;

            bool managed = false;
            for (PlayerbotMgr* mgr : owners)
                if (mgr->GetPlayerBot(member.guid) == bot)
                {
                    managed = true;
                    break;
                }
            if (inspecting)
                trace->PSendSysMessage("QP.4 bot managed by a human party member: {}", managed);
            if (!managed)
                continue;

            if (inspecting)
                trace->PSendSysMessage("QP.4 requested quest {} in bot log: {}", inspectQuest, InLog(bot, inspectQuest));

            for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
            {
                uint32 id = bot->GetQuestSlotQuestId(slot);
                Quest const* quest = id ? sObjectMgr->GetQuestTemplate(id) : nullptr;
                bool inspectObjective = inspecting && id == inspectQuest;
                bool creature = SingleCreature(quest);
                uint8 itemSlot = SingleItemSlot(quest);
                bool item = itemSlot != QUEST_ITEM_OBJECTIVES_COUNT;
                if (inspectObjective)
                    trace->PSendSysMessage("QP.4 quest {} basic candidate: creature={} item={}", id, creature, item);
                if (!creature && !item)
                    continue;

                QuestStatus status = bot->GetQuestStatus(id);
                if (inspectObjective)
                    trace->PSendSysMessage("QP.4 quest {}: status={} kill={} cast={} explore={} player-kills={} rep1={} rep2={} money={}",
                        id, unsigned(status), quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_KILL),
                        quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_CAST),
                        quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_EXPLORATION_OR_EVENT),
                        quest->GetPlayersSlain(), quest->GetRepObjectiveFaction(), quest->GetRepObjectiveFaction2(),
                        quest->GetRewOrReqMoney());
                if (status != QUEST_STATUS_INCOMPLETE && status != QUEST_STATUS_COMPLETE)
                    continue;

                // Retain the accepted QP.3 creature predicate. Item collection
                // does not depend on KILL/CAST; use its actual objective shape.
                // Non-counted additional objectives are still outside QP.4.
                if ((creature && !quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_KILL)) ||
                    quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_EXPLORATION_OR_EVENT) ||
                    quest->GetPlayersSlain() || quest->GetRepObjectiveFaction() ||
                    quest->GetRepObjectiveFaction2() || quest->GetRewOrReqMoney() < 0)
                    continue;

                uint32 entity, required, done;
                ObjectiveType type;
                if (item)
                {
                    // This is the core's stored quest-item progress, NOT an
                    // inventory estimate. Use const lookup: never operator[].
                    auto const& statuses = bot->getQuestStatusMap();
                    auto progress = statuses.find(id);
                    if (progress == statuses.end())
                    {
                        if (inspectObjective)
                            trace->SendSysMessage("QP.4 missing quest status row for item objective.");
                        continue;
                    }
                    entity = quest->RequiredItemId[itemSlot];
                    required = quest->RequiredItemCount[itemSlot];
                    done = progress->second.ItemCount[itemSlot];
                    type = ObjectiveType::Item;
                }
                else
                {
                    entity = static_cast<uint32>(quest->RequiredNpcOrGo[0]);
                    required = quest->RequiredNpcOrGoCount[0];
                    done = bot->GetQuestSlotCounter(slot, 0);
                    type = ObjectiveType::Monster;
                }
                if (inspectObjective)
                    trace->PSendSysMessage("QP.4 quest {} objective: {} {} slot={} actual={}/{}",
                        id, item ? "item" : "creature", entity, item ? uint32(itemSlot) : 0u, done, required);
                // Never invent a count or queue an unsupported wire value.
                if (done > required || required > 65535 || id > 2147483646u || entity > 2147483646u)
                    continue;
                desired.emplace(Sync::Key{member.guid, id}, AWQuestie::Objective{entity, done, required, type});
            }
        }
        return desired;
    }
#endif

    bool Queue(Player* receiver, Message kind, Sync::Key const& key, AWQuestie::Objective const& objective)
    {
        std::string wire = AWQuestie::Wire::Encode(kind, key.second, objective.entity, objective.done, objective.required, objective.type);
        if (wire.empty())
            return false;

        // Use GUIDs, not a stored Player*, so a previously advertised quest can
        // be removed even after its bot logs out. Never broadcast the packet.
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
    };

    std::mutex inspectMutex;
    std::map<ObjectGuid, InspectRequest> pendingInspections;

    void RequestInspect(ObjectGuid receiver, ObjectGuid bot, uint32 quest)
    {
        std::lock_guard<std::mutex> guard(inspectMutex);
        pendingInspections.insert_or_assign(receiver, InspectRequest{bot, quest});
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
#if AWQP_HAS_PLAYERBOTS
            if (!Human(receiver))
            {
                trace.SendSysMessage("QP.4 inspection stopped: human recipient is not ready.");
                continue;
            }
            Sync::Objectives desired = Collect(receiver, &trace, request.bot, request.quest);
            auto it = desired.find(Sync::Key{request.bot, request.quest});
            trace.PSendSysMessage("QP.4 collector: {} eligible objectives; requested objective eligible={}",
                desired.size(), it != desired.end());
            if (it != desired.end() && active && addon)
            {
                // Probe the *same* automatic packet builder with actual data,
                // directly to this GM. Do not mutate the reconciliation cache.
                bool queued = Queue(receiver, Message::Snapshot, it->first, it->second);
                trace.PSendSysMessage("QP.4 real snapshot probe: quest {} {}/{} queued={}",
                    request.quest, it->second.done, it->second.required, queued);
            }
#else
            trace.SendSysMessage("QP.4 inspection: Playerbots API unavailable.");
#endif
        }
    }

    class AWQuestiePlayerbotsWorld final : public WorldScript
    {
    public:
        AWQuestiePlayerbotsWorld() : WorldScript("AWQuestiePlayerbotsWorld") { }

        void OnAfterConfigLoad(bool reload) override
        {
            LOG_INFO("module", "AWQuestiePlayerbots QP.4 v1.0 {} - diagnostics {}, automatic sync {}, Playerbots API {}",
                reload ? "reloaded" : "initialised", Enabled() ? "enabled" : "disabled",
                AutoEnabled() ? "enabled" : "disabled", AWQP_HAS_PLAYERBOTS ? "available" : "unavailable");
            if (AutoConfigured() && !AWQP_HAS_PLAYERBOTS)
                LOG_ERROR("module", "AWQuestiePlayerbots AutoSync unavailable: PlayerbotMgr.h not found at build time");
        }

        void OnUpdate(uint32 diff) override
        {
            // OnWorldUpdate is called after map updates, on the world thread.
            // No quest/group state is read from map-thread player callbacks.
            if (diff < remaining)
            {
                remaining -= diff;
                return;
            }
            remaining = 1000; // coalesce slow ticks; never run a catch-up burst
            RunInspections();
            bool active = AutoEnabled();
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
#if AWQP_HAS_PLAYERBOTS
                if (active)
                    desired = Collect(receiver);
#endif
                if (it == recipients.end())
                {
                    if (desired.empty())
                        continue;
                    it = recipients.try_emplace(guid).first;
                }

                auto& state = it->second;
                // The client can /reload or miss its initial snapshot without
                // disconnecting. Refresh at most once per 30 polls; unchanged
                // objectives produce no intervening packets.
                bool refresh = ++state.polls >= 30;
                state.sync.Reconcile(desired, refresh,
                    [receiver](Message kind, Sync::Key const& key, AWQuestie::Objective const& obj)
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
                { "show",   Show,   SEC_GAMEMASTER, Console::No },
                { "update", Update, SEC_GAMEMASTER, Console::No },
                { "remove", Remove, SEC_GAMEMASTER, Console::No }
            };
            static ChatCommandTable root = { { "awqp", actions } };
            return root;
        }

    private:
        static Player* Target(ChatHandler* handler)
        {
            WorldSession* session = handler->GetSession();
            if (!session || !session->GetPlayer() || session->IsHeadless() ||
                session->GetSecurity() < SEC_GAMEMASTER)
                return nullptr;
            if (!Enabled() || !sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL))
            {
                handler->SendSysMessage("QP.2 requires AWQuestiePlayerbots and addon messages enabled.");
                return nullptr;
            }
            Player* player = session->GetPlayer();
            Player* bot = handler->getSelectedPlayer();
            if (!bot || bot == player || !bot->IsInWorld() || !bot->GetSession() ||
                !bot->GetSession()->IsHeadless() || !player->GetGroup() ||
                player->GetGroup() != bot->GetGroup() || player->GetGroup()->isRaidGroup())
            {
                handler->SendSysMessage("QP.2 requires a selected headless member of your non-raid party.");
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
            Player* bot = Target(handler);
            if (!bot || !id)
                return true;
            RequestInspect(handler->GetSession()->GetPlayer()->GetGUID(), bot->GetGUID(), id);
            handler->SendSysMessage("QP.4 inspection queued; expect a trace on the next world poll.");
            return true;
        }

        static bool Send(ChatHandler* handler, Message kind, uint32 id, uint32 count)
        {
            if (AutoEnabled())
            {
                handler->SendSysMessage("Turn AWQuestiePlayerbots.AutoSync off before sending synthetic QP.2 packets.");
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

void AddAWQuestiePlayerbotsScripts()
{
    new AWQuestiePlayerbotsWorld();
    new AWQuestieCommands();
}
