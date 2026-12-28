// QFA.6: only genuine unconsumed native shared-quest offers. No addon
// request can nominate a bot, sharer or quest to accept.
#include "AWQuestieSharePolicy.h"
#include "Config.h"
#include "Group.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "ServerScript.h"
#include "WorldPacket.h"
#include "WorldScript.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include <atomic>
#include <string>
#if __has_include("PlayerbotMgr.h") && __has_include("PlayerbotAI.h")
#include "PlayerbotMgr.h"
#include "PlayerbotAI.h"
#include "QuestPackets.h"
#define AWQ_SHARE_PLAYERBOTS 1
#else
#define AWQ_SHARE_PLAYERBOTS 0
#endif

namespace
{
    namespace Share=AWQuestie::Sharing;
    using Offer=Share::Offer<ObjectGuid>;
    using Preferences=Share::Preferences<ObjectGuid>;
    Share::Offers<ObjectGuid> shareOffers;
    // Packet hooks may run off the world thread. Config policy is loaded by
    // the world script and never dereferenced from a packet callback.
    std::atomic<bool> captureOffers{false};
    std::optional<Share::Mode> realmMode;
    bool overrideAllowed=false, debugShare=false;

    // CMSG_PUSHQUESTTOPARTY is THREADUNSAFE (world thread). The native
    // handler sends its sharing-result and DETAILS synchronously on that
    // thread. A spell-started quest may also send self-addressed DETAILS,
    // so divider and DETAILS alone are not sufficient proof.
    struct ShareIntent
    {
        ObjectGuid sharer;
        uint32 quest;
        Share::Clock::time_point started;
        std::optional<ObjectGuid> ticket;
    };
    thread_local std::optional<ShareIntent> intent;
    bool CurrentIntent()
    {
        return intent && Share::Clock::now()-intent->started <= std::chrono::seconds(2);
    }

#if AWQ_SHARE_PLAYERBOTS
    bool ShareReady(Player* p)
    {
        return p && p->IsInWorld() && p->GetSession() && p->GetSession()->GetPlayer()==p &&
            !p->GetSession()->PlayerLoading() && !p->GetSession()->PlayerLogout();
    }

    bool Holds(Player* p, uint32 quest)
    {
        for (uint8 i=0;i<MAX_QUEST_LOG_SIZE;++i)
            if (p->GetQuestSlotQuestId(i)==quest) return true;
        return false;
    }

    // Manager ownership, not account id, party leader, or the AI's mutable
    // GetMaster() pointer. Consider online controllers outside the party too.
    std::optional<ObjectGuid> Controller(Player* bot)
    {
        std::optional<ObjectGuid> result;
        for (auto const& [account,session] : sWorldSessionMgr->GetAllSessions())
        {
            auto* candidate=session ? session->GetPlayer():nullptr;
            if (!ShareReady(candidate) || session->IsHeadless()) continue;
            auto* mgr=sPlayerbotsMgr.GetPlayerbotMgr(candidate);
            if (!mgr || mgr->GetMaster()!=candidate || mgr->GetPlayerBot(bot->GetGUID())!=bot) continue;
            if (result && *result!=candidate->GetGUID()) return {}; // ambiguous ownership
            result=candidate->GetGUID();
        }
        return result;
    }

    char const* ProcessOffer(Offer const& offer, Share::Mode& effective, char const*& decline)
    {
        if (!realmMode) return "invalid-config";
        effective=*realmMode;
        auto* bot=ObjectAccessor::FindPlayer(offer.bot);
        auto* sharer=ObjectAccessor::FindPlayer(offer.sharer);
        if (!ShareReady(bot) || !bot->GetSession()->IsHeadless() || !ShareReady(sharer))
            return "unavailable";
        if (Holds(bot,offer.quest)) return "already-held";
        if (bot->GetDivider()!=offer.sharer) return "offer-consumed";
        auto* group=bot->GetGroup();
        if (!group || sharer->GetGroup()!=group || !group->IsMember(offer.bot) || !group->IsMember(offer.sharer) ||
            group->isRaidGroup() || group->isBGGroup() || group->isBFGroup() || !bot->IsInMap(sharer))
            return "not-ordinary-party";
        auto* ai=sPlayerbotsMgr.GetPlayerbotAI(bot);
        if (!ai || ai->GetBot()!=bot) return "not-playerbot";
        // Only this already-correlated, claimed offer for an actual bot in
        // a ready ordinary party may be declined. The core stores just a
        // divider GUID; never treat a divider alone as an offer identity.
        auto reject=[&](char const* reason)
        {
            if (!ShareReady(bot) || !bot->GetSession()->IsHeadless() ||
                !ShareReady(sharer) || bot->GetDivider()!=offer.sharer ||
                Holds(bot,offer.quest) || bot->GetGroup()!=group ||
                sharer->GetGroup()!=group || !group->IsMember(offer.bot) ||
                !group->IsMember(offer.sharer) || group->isRaidGroup() ||
                group->isBGGroup() || group->isBFGroup() || !bot->IsInMap(sharer))
                return reason;
            // Use precisely the native client decline path (GUID, quest ID,
            // decline enum). The handler sends feedback and clears its own
            // divider; never write the divider ourselves.
            WorldPacket packet(MSG_QUEST_PUSH_RESULT,13);
            packet << offer.sharer << uint32(offer.quest) << uint8(QUEST_PARTY_MSG_DECLINE_QUEST);
            WorldPackets::Quest::QuestPushResultClient response(std::move(packet));
            response.Read();
            bot->GetSession()->HandleQuestPushResult(response);
            decline=bot->GetDivider()==ObjectGuid{} ? "cleared" : "not-cleared";
            return reason;
        };
        if (overrideAllowed)
            if (auto controller=Controller(bot))
                if (auto preference=Preferences::Get(*controller)) effective=*preference;
        bool strategy=effective==Share::Mode::Strategy &&
            (ai->HasStrategy("quest",BOT_STATE_NON_COMBAT) || ai->HasStrategy("accept all quests",BOT_STATE_NON_COMBAT));
        if (!Share::Permits(effective,strategy)) return reject("policy-denied");
        auto const* quest=sObjectMgr->GetQuestTemplate(offer.quest);
        if (!quest || !Holds(sharer,offer.quest) || !sharer->CanShareQuest(offer.quest))
            return reject("not-shareable");
        if (bot->HasPendingBind() || !bot->CanInteractWithQuestGiver(sharer)) return reject("cannot-interact");
        if (uint32 itemId=quest->GetSrcItemId())
            if (auto const* item=sObjectMgr->GetItemTemplate(itemId))
                if (item->SellPrice>0) return reject("source-item-restricted");
        if (!bot->CanTakeQuest(quest,false)) return reject("ineligible");
        if (!bot->CanAddQuest(quest,false)) return reject("capacity");
        // CanAddQuest may send a native failure packet. Never send our own
        // acceptance feedback before the core actually adds the quest.
        if (bot->GetDivider()!=offer.sharer || Holds(bot,offer.quest)) return "offer-consumed";
        WorldPacket request(CMSG_QUESTGIVER_ACCEPT_QUEST,20);
        request << offer.sharer << uint32(offer.quest) << uint32(0);
        bot->GetSession()->HandleQuestgiverAcceptQuestOpcode(request);
        // Actual active slot, not the native handler's void return or ACK.
        // The native handler may decline; do not retry, clear divider, or
        // write quest state directly.
        return Holds(bot,offer.quest) ? "accepted" : "native-not-held";
    }
    void ProcessReady(Share::Clock::time_point now)
    {
        if (!captureOffers.load(std::memory_order_relaxed)) return;
        auto [ready,overflow]=shareOffers.Ready(now);
        if (overflow) LOG_INFO("module","QFA.6 share queue overflow - batch discarded");
        for (auto bot:ready)
        {
            auto offer=shareOffers.Claim(bot,now);
            if (!offer) continue;
            Share::Mode mode=Share::Mode::No;
            char const* decline="not-attempted";
            auto result=ProcessOffer(*offer,mode,decline);
            if (debugShare || std::string_view(result)=="accepted")
                LOG_INFO("module","QFA.6 share: bot={} sharer={} quest={} policy={} result={} decline={}",
                    offer->bot.GetCounter(),offer->sharer.GetCounter(),offer->quest,Share::Name(mode),result,decline);
        }
    }
#endif

    class AWQuestieSharePackets final : public ServerScript
    {
    public:
        AWQuestieSharePackets() : ServerScript("AWQuestieSharePackets",{SERVERHOOK_ON_PACKET_SENT,SERVERHOOK_CAN_PACKET_RECEIVE}) {}
        bool CanPacketReceive(WorldSession* session, WorldPacket const& packet) override
        {
            // Scope the intent to one incoming packet dispatch. Never block or
            // consume the native packet, and never retain a session pointer.
            intent.reset();
            if (!captureOffers.load(std::memory_order_relaxed) || !session ||
                !session->GetPlayer() || packet.GetOpcode()!=CMSG_PUSHQUESTTOPARTY || packet.size()!=4)
                return true;
            WorldPacket copy(packet);
            copy.rpos(0);
            uint32 quest=0;
            copy >> quest;
            if (quest) intent=ShareIntent{session->GetPlayer()->GetGUID(),quest,Share::Clock::now(),{}};
            return true;
        }

        void OnPacketSent(WorldSession* session, WorldPacket const& packet) override
        {
            if (!captureOffers.load(std::memory_order_relaxed) || !session || !session->GetPlayer()) return;
            auto opcode=packet.GetOpcode();
            if (opcode==MSG_QUEST_PUSH_RESULT && CurrentIntent() &&
                session->GetPlayer()->GetGUID()==intent->sharer)
            {
                // This is the server-to-sharer response, not a client result.
                // It establishes one recipient ticket immediately before
                // the real share-dialog packet. Only message SHARING counts.
                intent->ticket.reset();
                if (packet.size()==9)
                {
                    ObjectGuid recipient;
                    uint8 result=255;
                    WorldPacket copy(packet);
                    copy.rpos(0);
                    copy >> recipient >> result;
                    if (recipient.IsPlayer() && result==QUEST_PARTY_MSG_SHARING_QUEST)
                        intent->ticket=recipient;
                }
                return;
            }
            if (!session->IsHeadless()) return;
            auto* bot=session->GetPlayer();
            if (opcode==SMSG_QUEST_CONFIRM_ACCEPT || opcode==SMSG_QUESTGIVER_REQUEST_ITEMS ||
                opcode==SMSG_GOSSIP_MESSAGE || opcode==SMSG_GOSSIP_COMPLETE)
            {
                shareOffers.Cancel(bot->GetGUID());
                if (CurrentIntent() && intent->ticket==bot->GetGUID()) intent->ticket.reset();
                return;
            }
            if (opcode!=SMSG_QUESTGIVER_QUEST_DETAILS) return;
            // Any new DETAILS invalidates the old, even if unrelated or
            // malformed. Do not infer a share from a player's own NPC quest.
            shareOffers.Cancel(bot->GetGUID());
            if (!CurrentIntent() || intent->ticket!=bot->GetGUID()) return;
            intent->ticket.reset(); // one-use evidence
            if (packet.size()<20) return;
            ObjectGuid recipient,sharer;
            uint32 quest=0;
            WorldPacket copy(packet);
            copy.rpos(0);
            copy >> recipient >> sharer >> quest;
            if (!quest || quest!=intent->quest || sharer!=intent->sharer ||
                recipient!=bot->GetGUID() || !sharer.IsPlayer() ||
                sharer==recipient || bot->GetDivider()!=sharer) return;
            shareOffers.Observe({recipient,sharer,quest,Share::Clock::now()});
        }
    };

    class AWQuestieShareSessions final : public PlayerScript
    {
    public:
        AWQuestieShareSessions() : PlayerScript("AWQuestieShareSessions",{PLAYERHOOK_ON_LOGIN,PLAYERHOOK_ON_LOGOUT}) {}
        void OnPlayerLogin(Player* player) override { Reset(player); }
        void OnPlayerLogout(Player* player) override { Reset(player); }
    private:
        static void Reset(Player* player)
        {
            if (!player) return;
            shareOffers.CancelRelated(player->GetGUID());
            if (intent && (intent->sharer==player->GetGUID() || intent->ticket==player->GetGUID()))
                intent.reset();
            Preferences::Set(player->GetGUID(),Share::Mode::Default);
        }
    };

    class AWQuestieShareWorld final : public WorldScript
    {
    public:
        AWQuestieShareWorld() : WorldScript("AWQuestieShareWorld",{WORLDHOOK_ON_AFTER_CONFIG_LOAD,WORLDHOOK_ON_UPDATE}) {}
        void OnAfterConfigLoad(bool reload) override
        {
            captureOffers.store(false,std::memory_order_relaxed);
            intent.reset();
            shareOffers.Clear();
            bool enabled=sConfigMgr->GetOption<bool>("AWQuestieForAll.Enabled",false);
            auto configured=Share::Parse(sConfigMgr->GetOption<std::string>("AWQuestieForAll.BotsAutoAcceptQuests","strategy"));
            realmMode=configured && *configured!=Share::Mode::Default ? configured : std::nullopt;
            overrideAllowed=enabled && realmMode.has_value() &&
                sConfigMgr->GetOption<bool>("AWQuestieForAll.AllowQuestSharePolicyOverride",true);
            debugShare=sConfigMgr->GetOption<bool>("AWQuestieForAll.DevelopmentProbe",false);
            if (!overrideAllowed) Preferences::Clear();
            // Even realm policy no resolves genuine, unconsumed native offers
            // by declining them. Master disable and invalid config remain inert.
            bool active=enabled && AWQ_SHARE_PLAYERBOTS && realmMode.has_value();
            captureOffers.store(active,std::memory_order_relaxed);
            LOG_INFO("module","AWQuestieForAll QFA.6 v1.1 {} - bot quest acceptance policy={} override={} Playerbots API={} active={}",
                reload?"reloaded":"initialised", realmMode?Share::Name(*realmMode):"invalid (disabled)",
                overrideAllowed, bool(AWQ_SHARE_PLAYERBOTS), active);
        }
        void OnUpdate(uint32 diff) override
        {
            if (diff<remaining) { remaining-=diff; return; }
            remaining=250;
            intent.reset(); // no dispatch evidence survives into world polling
#if AWQ_SHARE_PLAYERBOTS
            ProcessReady(Share::Clock::now());
#endif
        }
    private:
        uint32 remaining=250;
    };
}

void AddAWQuestieShareScripts()
{
    new AWQuestieSharePackets();
    new AWQuestieShareSessions();
    new AWQuestieShareWorld();
}
