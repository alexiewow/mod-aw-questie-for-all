#pragma once
#include "AWQuestieBotAccess.h"
#include "Config.h"
#include "Group.h"
#include "ObjectMgr.h"
#include <string>
#include <string_view>

namespace AWQuestie::BotFeedback
{
    // Feedback is for a final, actually attempted share only. Do not call
    // while advertising eligibility, on replay, or for a native-consumed offer.
    inline void ShareResult(Player* bot,Player* sharer,uint32 id,std::string_view status)
    {
#if AWQ_PLAYERBOTS_API
        if (!sConfigMgr->GetOption<bool>("AWQuestieForAll.BotsAnnounceQuestShares",true) ||
            !BotAccess::Verified(bot) || !BotAccess::Ready(sharer) || sharer->GetSession()->IsHeadless() ||
            bot==sharer) return;
        auto* group=bot->GetGroup();
        if (!group || group!=sharer->GetGroup() || group->isRaidGroup() || group->isBGGroup() || group->isBFGroup() ||
            !group->IsMember(bot->GetGUID()) || !group->IsMember(sharer->GetGUID())) return;
        auto const* quest=sObjectMgr->GetQuestTemplate(id);
        std::string title=quest?quest->GetTitle():std::to_string(id);
        std::string message;
        if (status=="accepted") message="Accepted ["+title+"]";
        else if (status=="already-held") message="Already on ["+title+"]";
        else
        {
            std::string_view reason="quest could not be accepted";
            if (status=="ineligible") reason="quest requirements not met";
            else if (status=="policy-denied") reason="sharing disabled by bot policy";
            else if (status=="capacity") reason="unable to add quest";
            else if (status=="busy") reason="another quest offer pending";
            else if (status=="cannot-interact") reason="cannot interact with quest holder";
            else if (status=="not-shareable" || status=="source-item-restricted") reason="quest cannot be shared";
            message="Cannot accept ["+title+"]: "+std::string(reason);
        }
        // Use Playerbots' native whisper API with the actual sharer, rather
        // than TellMaster, which may target another player or suppress repeats.
        auto* ai=sPlayerbotsMgr.GetPlayerbotAI(bot);
        if (ai && ai->GetBot()==bot) ai->Whisper(message,sharer->GetName());
#else
        (void)bot; (void)sharer; (void)id; (void)status;
#endif
    }
    // Announce only a verified native removal, to the actual requester.
    inline bool AbandonResult(Player* bot,Player* requester,uint32 id)
    {
#if AWQ_PLAYERBOTS_API
        if (!sConfigMgr->GetOption<bool>("AWQuestieForAll.BotsAnnounceQuestAbandons",true) ||
            !BotAccess::Verified(bot) || !BotAccess::Ready(requester) || requester->GetSession()->IsHeadless() ||
            bot==requester) return false;
        auto* group=bot->GetGroup();
        if (!group || group!=requester->GetGroup() || group->isRaidGroup() || group->isBGGroup() || group->isBFGroup() ||
            !group->IsMember(bot->GetGUID()) || !group->IsMember(requester->GetGUID())) return false;
        auto const* quest=sObjectMgr->GetQuestTemplate(id);
        auto* ai=sPlayerbotsMgr.GetPlayerbotAI(bot);
        return ai && ai->GetBot()==bot &&
            ai->Whisper("Abandoned ["+(quest?quest->GetTitle():std::to_string(id))+"]",requester->GetName());
#else
        (void)bot; (void)requester; (void)id;
        return false;
#endif
    }

}
