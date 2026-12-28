#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace AWQuestie
{
    // Server-native state only. No Questie wire types, objective indices,
    // client completion formula, or pointers into the core.
    enum class QuestLifecycle : std::uint8_t { Unknown, Incomplete, Complete, Failed, Other };
    enum class SlotSource : std::uint8_t { NpcOrGameObject, Item };

    inline char const* LifecycleName(QuestLifecycle lifecycle)
    {
        switch (lifecycle)
        {
            case QuestLifecycle::Incomplete: return "incomplete";
            case QuestLifecycle::Complete: return "complete";
            case QuestLifecycle::Failed: return "failed";
            case QuestLifecycle::Other: return "other";
            default: return "unknown";
        }
    }

    struct CountedSlot
    {
        SlotSource source;
        std::uint8_t slot; // original zero-based template slot, not Questie index
        std::int64_t target; // positive NPC, negative gameobject, or unsigned item ID
        std::uint32_t required;
        std::optional<std::uint32_t> done; // absent is unknown, never invented zero

        bool operator==(CountedSlot const&) const = default;
    };

    struct QuestState
    {
        std::uint32_t id;
        std::uint16_t logSlot;
        QuestLifecycle lifecycle = QuestLifecycle::Unknown;
        bool templateKnown = false;
        bool kill = false;
        bool cast = false;
        bool explorationOrEvent = false;
        std::uint32_t playersSlainRequired = 0;
        std::uint32_t reputationFaction1 = 0;
        std::uint32_t reputationFaction2 = 0;
        std::int32_t rewardOrRequiredMoney = 0;
        // Includes malformed nonempty slots, so a later policy can reject
        // rather than silently discard them. No client-visible ordering implied.
        std::vector<CountedSlot> counted;
    };

    template<class Guid>
    struct CharacterState
    {
        Guid guid;
        std::vector<QuestState> quests;
    };
}
