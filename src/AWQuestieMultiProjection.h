#pragma once

#include "AWQuestieLegacyProjection.h"
#include <algorithm>
#include <array>
#include <iterator>

namespace AWQuestie
{
    struct MultiLayout
    {
        std::uint32_t quest;
        // Questie objective index order, zero-terminated if fewer than 10.
        // Positive = NPC, negative = item (NOT the core's GO sign).
        std::array<std::int32_t, Wire::MaxObjectives> targets;
    };

    inline constexpr MultiLayout MultiLayouts[] = {
#include "AWQuestieMultiLayouts.inc"
    };

    inline MultiLayout const* FindMultiLayout(std::uint32_t id)
    {
        auto it = std::lower_bound(std::begin(MultiLayouts), std::end(MultiLayouts), id,
            [](MultiLayout const& layout, std::uint32_t quest) { return layout.quest < quest; });
        return it != std::end(MultiLayouts) && it->quest == id ? it : nullptr;
    }

    enum class MultiResult { Eligible, UnsupportedRequirements, NoLayout, ShapeMismatch, InvalidCounter, Oversized };

    inline char const* MultiResultName(MultiResult result)
    {
        switch (result)
        {
            case MultiResult::Eligible: return "eligible";
            case MultiResult::NoLayout: return "no verified Questie layout";
            case MultiResult::ShapeMismatch: return "core/Questie layout mismatch";
            case MultiResult::InvalidCounter: return "unknown or invalid counter";
            case MultiResult::Oversized: return "oversized snapshot";
            default: return "unsupported lifecycle or requirements";
        }
    }

    struct MultiProjection
    {
        MultiResult result;
        ObjectiveVector objectives;
    };

    inline MultiProjection ProjectMulti(QuestState const& quest)
    {
        auto reject = [](MultiResult result) { return MultiProjection{result, {}}; };
        if (!quest.templateKnown || quest.counted.size() < 2 ||
            (quest.lifecycle != QuestLifecycle::Incomplete && quest.lifecycle != QuestLifecycle::Complete) ||
            quest.explorationOrEvent || quest.playersSlainRequired ||
            quest.reputationFaction1 || quest.reputationFaction2 || quest.rewardOrRequiredMoney < 0)
            return reject(MultiResult::UnsupportedRequirements);

        auto layout = FindMultiLayout(quest.id);
        if (!layout)
            return reject(MultiResult::NoLayout);

        // A complete, unambiguous one-to-one match between original core
        // slots and the Questie order. Never use the raw slot number as the
        // Questie index, and never publish a subset of a mismatching quest.
        ObjectiveVector result;
        for (auto target : layout->targets)
        {
            if (!target)
                break;
            auto source = target > 0 ? SlotSource::NpcOrGameObject : SlotSource::Item;
            std::int64_t entity = target > 0 ? target : -static_cast<std::int64_t>(target);
            auto matches = [&](CountedSlot const& slot) { return slot.source == source && slot.target == entity; };
            auto found = std::find_if(quest.counted.begin(), quest.counted.end(), matches);
            if (found == quest.counted.end() ||
                std::find_if(std::next(found), quest.counted.end(), matches) != quest.counted.end())
                return reject(MultiResult::ShapeMismatch);
            if (source == SlotSource::NpcOrGameObject && !quest.kill)
                return reject(MultiResult::UnsupportedRequirements);
            if (!found->done || !found->required || found->required > 65535 ||
                *found->done > found->required)
                return reject(MultiResult::InvalidCounter);
            result.values.push_back({static_cast<std::uint32_t>(entity), *found->done, found->required,
                source == SlotSource::Item ? ObjectiveType::Item : ObjectiveType::Monster});
        }
        if (result.values.size() != quest.counted.size())
            return reject(MultiResult::ShapeMismatch);
        if (Wire::Encode(Message::Snapshot, quest.id, result.values).empty())
            return reject(MultiResult::Oversized);
        return {MultiResult::Eligible, std::move(result)};
    }
}
