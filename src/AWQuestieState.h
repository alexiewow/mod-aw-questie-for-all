#pragma once

#include <cstdint>
#include <optional>
#include <string>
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

    // Native condition keys are kind + source slot; the target is a value,
    // never a client objective index. Timer and money are conditions, not
    // assumed members of Questie's regular-objective denominator.
    enum class ConditionKind : std::uint8_t
    {
        CreatureCredit, ObjectCredit, UnknownCredit, Item, PlayerKills,
        ExplorationEvent, Reputation, RequiredMoney, Timer
    };

    inline char const* ConditionName(ConditionKind kind)
    {
        switch (kind)
        {
            case ConditionKind::CreatureCredit: return "creature-credit";
            case ConditionKind::ObjectCredit: return "object-credit";
            case ConditionKind::UnknownCredit: return "unknown-credit";
            case ConditionKind::Item: return "item";
            case ConditionKind::PlayerKills: return "player-kills";
            case ConditionKind::ExplorationEvent: return "exploration/event";
            case ConditionKind::Reputation: return "reputation";
            case ConditionKind::RequiredMoney: return "required-money";
            case ConditionKind::Timer: return "timer-ms";
        }
        return "unknown";
    }

    struct NativeCondition
    {
        ConditionKind kind;
        std::uint8_t slot;
        std::uint32_t target; // positive entity/faction ID; 0 if not applicable
        std::int64_t required; // signed reputation threshold, timer ms, money copper
        std::optional<std::int64_t> actual; // null = unknown/not exposed; no wallet amount
        std::optional<bool> satisfied; // null = not established; not overall quest readiness
        bool operator==(NativeCondition const&) const = default;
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

        // Native-only details are populated by full capture; compatibility
        // polling deliberately skips the extra condition/metadata reads.
        // Keep the accepted compatibility projection's counters/lifecycle
        // intact above. The active status row is authoritative for AW state;
        // GetQuestStatus can also report historical rewards without a row.
        bool nativeCaptured = false; // false means no native condition array was collected
        bool statusRowKnown = false;
        QuestLifecycle activeLifecycle = QuestLifecycle::Unknown;
        std::uint32_t rawSlotState = 0;
        std::uint32_t rawSlotTime = 0; // core slot deadline/sentinel, not remaining ms
        std::int32_t zoneOrSort = 0;
        std::int32_t questLevel = 0;
        std::uint32_t questFlags = 0;
        std::uint32_t questMethod = 0;
        bool repeatable = false;
        bool seasonal = false;
        bool timed = false;
        bool deliver = false;
        bool speakTo = false;
        bool playerKill = false;
        std::vector<NativeCondition> conditions;

        bool operator==(QuestState const&) const = default;
    };

    template<class Guid>
    struct CharacterState
    {
        Guid guid;
        std::vector<QuestState> quests;
        bool operator==(CharacterState const&) const = default;
    };

    template<class Guid>
    struct CatalogueMember
    {
        Guid guid;
        std::string name;
        // Unavailable roster member != ready member with an empty quest log.
        // Never present stale/offline progress or infer a removal reason.
        std::optional<CharacterState<Guid>> state;
        bool operator==(CatalogueMember const&) const = default;
    };

}
