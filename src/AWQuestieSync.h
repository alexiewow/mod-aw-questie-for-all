#pragma once

#include "AWQuestieWire.h"
#include <map>
#include <utility>

namespace AWQuestie
{
    struct Objective
    {
        std::uint32_t entity;
        std::uint32_t done;
        std::uint32_t required;
        ObjectiveType type = ObjectiveType::Monster;

        bool SameTarget(Objective const& other) const
        {
            return entity == other.entity && type == other.type;
        }

        bool operator==(Objective const&) const = default;
    };

    // One cache per human recipient. Keys identify the bot and quest, not
    // the group or a Player pointer. No game objects outlive a world tick.
    template<class Guid>
    class SyncState
    {
    public:
        using Key = std::pair<Guid, std::uint32_t>;
        using Objectives = std::map<Key, Objective>;

        bool Empty() const { return published.empty(); }

        // send(kind, key, objective) returns true only if the packet was queued.
        // Remove old tooltip registrations before publishing a replacement objective.
        // A failed send leaves the old state available for a later retry.
        template<class Send>
        void Reconcile(Objectives const& desired, bool refresh, Send&& send)
        {
            for (auto it = published.begin(); it != published.end(); )
            {
                auto next = desired.find(it->first);
                if ((next == desired.end() || !next->second.SameTarget(it->second)) &&
                    send(Message::Remove, it->first, it->second))
                    it = published.erase(it);
                else
                    ++it;
            }

            for (auto const& [key, objective] : desired)
            {
                auto old = published.find(key);
                if (old != published.end() && !old->second.SameTarget(objective))
                    continue; // old tooltip removal failed; retry next poll
                bool snapshot = refresh || old == published.end();
                if ((snapshot || old->second != objective) &&
                    send(snapshot ? Message::Snapshot : Message::Update, key, objective))
                    published.insert_or_assign(key, objective);
            }
        }

    private:
        Objectives published;
    };
}
