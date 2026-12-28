#pragma once

#include "AWQuestieState.h"
#include "AWQuestieSync.h"

namespace AWQuestie
{
    // QP.4 compatibility policy ONLY. In particular, do not silently broaden
    // the established creature predicate to other slot shapes. Future Questie
    // multi-objective and AW protocol projections will be separate policies.
    struct LegacyProjection
    {
        bool creature = false;
        bool item = false;
        bool missingItemProgress = false;
        // Candidate after status/shape checks, even if outside wire bounds.
        std::optional<CountedSlot> selected;
        std::optional<Objective> objective;
    };

    inline LegacyProjection ProjectLegacy(QuestState const& quest)
    {
        LegacyProjection result;
        if (!quest.templateKnown)
            return result;

        CountedSlot const* firstCreature = nullptr;
        CountedSlot const* singleItem = nullptr;
        bool otherCreatureTarget = false, anyItemTarget = false;
        bool anyCreatureSlot = false, malformedOrMultipleItems = false;
        for (auto const& slot : quest.counted)
        {
            if (slot.source == SlotSource::NpcOrGameObject)
            {
                anyCreatureSlot = true;
                if (slot.slot == 0 && slot.target > 0 && slot.required)
                    firstCreature = &slot;
                else if (slot.slot != 0 && slot.target)
                    otherCreatureTarget = true;
            }
            else
            {
                anyItemTarget |= slot.target != 0;
                if (singleItem || !slot.target || !slot.required)
                    malformedOrMultipleItems = true;
                else
                    singleItem = &slot;
            }
        }
        result.creature = firstCreature && !otherCreatureTarget && !anyItemTarget;
        result.item = singleItem && !anyCreatureSlot && !malformedOrMultipleItems;
        if ((!result.creature && !result.item) ||
            (quest.lifecycle != QuestLifecycle::Incomplete && quest.lifecycle != QuestLifecycle::Complete) ||
            (result.creature && !quest.kill) || quest.explorationOrEvent ||
            quest.playersSlainRequired || quest.reputationFaction1 || quest.reputationFaction2 ||
            quest.rewardOrRequiredMoney < 0)
            return result;

        auto const& slot = result.item ? *singleItem : *firstCreature;
        if (!slot.done)
        {
            result.missingItemProgress = result.item;
            return result;
        }
        result.selected = slot;
        if (*slot.done > slot.required || slot.required > 65535 ||
            quest.id > 2147483646u || slot.target > 2147483646LL)
            return result;
        result.objective = Objective{static_cast<std::uint32_t>(slot.target), *slot.done, slot.required,
            result.item ? ObjectiveType::Item : ObjectiveType::Monster};
        return result;
    }
}
