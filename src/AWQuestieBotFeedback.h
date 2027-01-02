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
}
