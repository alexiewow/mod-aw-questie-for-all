#pragma once
#include "Player.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include <optional>

#if __has_include("PlayerbotMgr.h") && __has_include("PlayerbotAI.h")
#include "PlayerbotMgr.h"
#include "PlayerbotAI.h"
#define AWQ_PLAYERBOTS_API 1
#else
#define AWQ_PLAYERBOTS_API 0
#endif

namespace AWQuestie::BotAccess
{
    inline bool Ready(Player* p)
    {
        return p && p->IsInWorld() && p->GetSession() && p->GetSession()->GetPlayer()==p &&
            !p->GetSession()->PlayerLoading() && !p->GetSession()->PlayerLogout();
    }
    inline bool Verified(Player* p)
    {
#if AWQ_PLAYERBOTS_API
        if (!Ready(p) || !p->GetSession()->IsHeadless()) return false;
        auto* ai=sPlayerbotsMgr.GetPlayerbotAI(p);
        return ai && ai->GetBot()==p;
#else
        (void)p;
        return false;
#endif
    }
    // Manager ownership, not account ID, party leader, or mutable AI master.
    // An ambiguous manager assignment grants no controller privilege.
    inline std::optional<ObjectGuid> Controller(Player* bot)
    {
#if AWQ_PLAYERBOTS_API
        std::optional<ObjectGuid> result;
        for (auto const& [account,session] : sWorldSessionMgr->GetAllSessions())
        {
            auto* candidate=session ? session->GetPlayer():nullptr;
            if (!Ready(candidate) || session->IsHeadless()) continue;
            auto* mgr=sPlayerbotsMgr.GetPlayerbotMgr(candidate);
            if (!mgr || mgr->GetMaster()!=candidate || mgr->GetPlayerBot(bot->GetGUID())!=bot) continue;
            if (result && *result!=candidate->GetGUID()) return {};
            result=candidate->GetGUID();
        }
        return result;
#else
        (void)bot;
        return {};
#endif
    }
}
