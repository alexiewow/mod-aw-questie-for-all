// QFA.0: read-only development probes, not the production AW quest protocol.
#include "AWQuestieProtocol.h"
#include "Chat.h"
#include "Config.h"
#include "Group.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "ServerScript.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldScript.h"
#include "WorldSession.h"
#include <chrono>
#include <mutex>
#include <string_view>
#include <vector>

namespace
{
    constexpr std::string_view Prefix = "AWQ";
    constexpr std::string_view Ping = "AWQ\t1\tPING\t";
    constexpr std::size_t MaxNonce = 24;
    constexpr std::size_t MaxOffers = 64;

    bool ProbeEnabled()
    {
        return sConfigMgr->GetOption<bool>("AWQuestieForAll.Enabled", false) &&
            sConfigMgr->GetOption<bool>("AWQuestieForAll.DevelopmentProbe", false);
    }

    bool Reserved(uint32 language, std::string_view msg)
    {
        return language == LANG_ADDON &&
            (msg == Prefix || msg.starts_with("AWQ\t"));
    }

    std::string_view ParsePing(std::string_view msg)
    {
        if (!msg.starts_with(Ping))
            return {};
        auto nonce = msg.substr(Ping.size());
        if (nonce.empty() || nonce.size() > MaxNonce)
            return {};
        for (char c : nonce)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_'))
                return {};
        return nonce;
    }

    bool ProbeReady(Player* player)
    {
        return player && player->IsInWorld() && player->GetSession() &&
            player->GetSession()->GetPlayer() == player &&
            !player->GetSession()->PlayerLoading() && !player->GetSession()->PlayerLogout();
    }

    // Reserve the prefix even while the probe is off. Do not allow a client
    // to impersonate an AW server response by whispering or broadcasting it.
    class AWQuestieProbeChat final : public PlayerScript
    {
    public:
        AWQuestieProbeChat() : PlayerScript("AWQuestieProbeChat", {
            PLAYERHOOK_CAN_PLAYER_USE_CHAT, PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT,
            PLAYERHOOK_CAN_PLAYER_USE_GROUP_CHAT, PLAYERHOOK_CAN_PLAYER_USE_GUILD_CHAT,
            PLAYERHOOK_CAN_PLAYER_USE_CHANNEL_CHAT }) {}

        bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 lang,
            std::string& msg, Player* receiver) override
        {
            if (!Reserved(lang, msg))
                return true;
            // AWQP uses the same reserved prefix and self-whisper transport as
            // the GM probe, but has its own gate and no GM requirement.
            if (auto request = AWQuestie::Protocol::Parse(msg))
            {
                if (sConfigMgr->GetOption<bool>("AWQuestieForAll.Enabled", false) &&
                    sConfigMgr->GetOption<bool>("AWQuestieForAll.Protocol.AlexieWoW", false) &&
                    sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL) &&
                    type == CHAT_MSG_WHISPER && player == receiver && ProbeReady(player) &&
                    !player->GetSession()->IsHeadless())
                    AWQuestie::Protocol::Inbox<ObjectGuid>::Push(player->GetGUID(), std::move(*request));
                return false;
            }
            if (!ProbeEnabled() || !sWorld->getBoolConfig(CONFIG_ADDON_CHANNEL) ||
                type != CHAT_MSG_WHISPER || player != receiver || !ProbeReady(player) ||
                player->GetSession()->IsHeadless() || player->GetSession()->GetSecurity() < SEC_GAMEMASTER)
                return false;

            auto nonce = ParsePing(msg);
            if (nonce.empty())
                return false;
            {
                // A single bounded, process-wide throttle for this GM-only
                // probe. Not a per-client production protocol rate limiter.
                std::lock_guard lock(pingMutex);
                auto now = std::chrono::steady_clock::now();
                if (now < nextPing)
                    return false;
                nextPing = now + std::chrono::milliseconds(250);
            }

            std::string reply = "AWQ\t1\tPONG\t";
            reply.append(nonce);
            WorldPacket packet;
            ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, player, player, reply);
            player->GetSession()->SendPacket(&packet);
            return false; // never relay the original request
        }

        bool OnPlayerCanUseChat(Player*, uint32, uint32 lang, std::string& msg) override
        { return !Reserved(lang, msg); }
        bool OnPlayerCanUseChat(Player*, uint32, uint32 lang, std::string& msg, Group*) override
        { return !Reserved(lang, msg); }
        bool OnPlayerCanUseChat(Player*, uint32, uint32 lang, std::string& msg, Guild*) override
        { return !Reserved(lang, msg); }
        bool OnPlayerCanUseChat(Player*, uint32, uint32 lang, std::string& msg, Channel*) override
        { return !Reserved(lang, msg); }

    private:
        std::mutex pingMutex;
        std::chrono::steady_clock::time_point nextPing = std::chrono::steady_clock::time_point::min();
    };

    struct Offer
    {
        ObjectGuid recipient, sharer;
        uint32 quest;
    };
    std::mutex offerMutex;
    std::vector<Offer> offers;
    bool overflow = false;

    class AWQuestieProbePackets final : public ServerScript
    {
    public:
        AWQuestieProbePackets() : ServerScript("AWQuestieProbePackets", { SERVERHOOK_ON_PACKET_SENT }) {}

        void OnPacketSent(WorldSession* session, WorldPacket const& packet) override
        {
            // Core's ordinary native quest-share path sets divider and
            // sends DETAILS with the recipient's own GUID as quest giver.
            // OnPacketSent runs even when the bot has no socket.
            if (packet.GetOpcode() != SMSG_QUESTGIVER_QUEST_DETAILS ||
                !session || !session->IsHeadless() || !ProbeEnabled())
                return;
            Player* bot = session->GetPlayer();
            if (!bot || packet.size() < 20)
                return;
            // Two fixed-width uint64 GUIDs and a uint32 quest ID. Read a
            // private copy without changing the delivered packet's cursor.
            WorldPacket copy(packet);
            copy.rpos(0);
            Offer offer{};
            copy >> offer.recipient >> offer.sharer >> offer.quest;
            if (!offer.quest || offer.recipient != bot->GetGUID() ||
                !offer.sharer.IsPlayer() || offer.sharer == offer.recipient ||
                bot->GetDivider() != offer.sharer)
                return;

            // Queue only values, never retain session/player pointers.
            // Observations are bounded between world polls.
            std::lock_guard lock(offerMutex);
            if (offers.size() >= MaxOffers)
                overflow = true;
            else
                offers.push_back(offer);
        }
    };

    class AWQuestieProbeWorld final : public WorldScript
    {
    public:
        AWQuestieProbeWorld() : WorldScript("AWQuestieProbeWorld", {
            WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_UPDATE }) {}

        void OnAfterConfigLoad(bool reload) override
        {
            LOG_INFO("module", "AWQuestieForAll QFA.0 v1.0 {} - development probe {}",
                reload ? "reloaded" : "initialised", ProbeEnabled() ? "enabled" : "disabled");
            // Do not keep observations across a config reload.
            std::lock_guard lock(offerMutex);
            offers.clear();
            overflow = false;
        }

        void OnUpdate(uint32 diff) override
        {
            if (diff < remaining)
            {
                remaining -= diff;
                return;
            }
            remaining = 1000;
            std::vector<Offer> batch;
            bool dropped;
            {
                std::lock_guard lock(offerMutex);
                batch.swap(offers);
                dropped = overflow;
                overflow = false;
            }
            if (!ProbeEnabled())
                return;
            if (dropped)
                LOG_INFO("module", "QFA.0 share observation queue full; additional offers omitted.");
            for (Offer const& offer : batch)
            {
                // Read live state only on the world thread after map updates.
                // Playerbots may already have accepted the genuine offer.
                Player* bot = ObjectAccessor::FindPlayer(offer.recipient);
                Player* sharer = ObjectAccessor::FindPlayer(offer.sharer);
                bool ready = ProbeReady(bot) && bot->GetSession()->IsHeadless();
                bool sharerReady = ProbeReady(sharer);
                Group* group = ready ? bot->GetGroup() : nullptr;
                bool sameParty = group && sharerReady && sharer->GetGroup() == group &&
                    group->IsMember(offer.recipient) && group->IsMember(offer.sharer) &&
                    !group->isRaidGroup() && !group->isBGGroup() && !group->isBFGroup();
                bool held = false;
                if (ready)
                    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
                        if (bot->GetQuestSlotQuestId(slot) == offer.quest)
                        {
                            held = true;
                            break;
                        }
                LOG_INFO("module", "QFA.0 share offer: bot={} sharer={} quest={} ready={} sharer-ready={} same-party={} pending-divider={} held={}",
                    offer.recipient.GetCounter(), offer.sharer.GetCounter(), offer.quest,
                    ready, sharerReady, sameParty, ready && bot->GetDivider() == offer.sharer, held);
            }
        }

    private:
        uint32 remaining = 1000;
    };
}

void AddAWQuestieDiagnosticsScripts()
{
    new AWQuestieProbeChat();
    new AWQuestieProbePackets();
    new AWQuestieProbeWorld();
}
