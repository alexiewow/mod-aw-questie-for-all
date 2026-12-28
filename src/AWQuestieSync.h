#pragma once

#include "AWQuestieWire.h"
#include <map>
#include <utility>
#include <vector>

namespace AWQuestie
{
    struct ObjectiveVector
    {
        std::vector<Objective> values;

        bool SameTarget(ObjectiveVector const& other) const
        {
            if (values.size() != other.values.size())
                return false;
            for (std::size_t i = 0; i < values.size(); ++i)
                if (!values[i].SameTarget(other.values[i]))
                    return false;
            return true;
        }

        bool operator==(ObjectiveVector const&) const = default;
    };

    // One cache per human recipient. Keys identify the source character and quest, not
    // the group or a Player pointer. No game objects outlive a world tick.
    template<class Guid, class Value = Objective>
    class SyncState
    {
    public:
        using Key = std::pair<Guid, std::uint32_t>;
        using Objectives = std::map<Key, Value>;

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
