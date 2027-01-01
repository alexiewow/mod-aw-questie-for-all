#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace AWQuestie::Metadata
{
    // World-thread only. Keys and values own their data: no template, player,
    // party, or session pointers and no live objective counters.
    using Key = std::tuple<std::uint32_t, int, unsigned>; // quest, locale, wire format
    using Clock = std::chrono::steady_clock;
    inline constexpr std::size_t MaxEntries = 1000;
    inline constexpr std::size_t MaxPayloadBytes = std::numeric_limits<std::size_t>::max();
    inline constexpr auto Lifetime = std::chrono::seconds(3600);

    struct Counters
    {
        std::uint64_t hits=0, misses=0, evictions=0, expired=0, invalidations=0;
    };

    class Cache
    {
        struct Entry
        {
            std::string schema, row;
            Clock::time_point created;
            std::list<Key>::iterator recent;
        };
        std::map<Key,Entry> entries;
        std::list<Key> recent; // most recently used first
        std::size_t bytes=0;
        std::size_t maxEntries, maxBytes;
        Clock::duration lifetime;
        Counters counters;

        void Erase(std::map<Key,Entry>::iterator it)
        {
            bytes-=it->second.row.size()+it->second.schema.size();
            recent.erase(it->second.recent);
            entries.erase(it);
        }

    public:
        explicit Cache(std::size_t count=MaxEntries, std::size_t payload=MaxPayloadBytes,
            Clock::duration age=Lifetime) : maxEntries(count),maxBytes(payload),lifetime(age) {}
        Cache(Cache const&)=delete;
        Cache& operator=(Cache const&)=delete;

        template<class Builder>
        std::string Get(Key key, std::string schema, Builder build, Clock::time_point now=Clock::now())
        {
            if (auto it=entries.find(key); it!=entries.end())
            {
                auto& entry=it->second;
                if (entry.schema==schema && (lifetime==Clock::duration::zero() || now-entry.created<lifetime))
                {
                    ++counters.hits;
                    recent.splice(recent.begin(),recent,entry.recent);
                    return entry.row;
                }
                if (lifetime!=Clock::duration::zero() && now-entry.created>=lifetime) ++counters.expired;
                Erase(it);
            }
            ++counters.misses;
            auto row=build();
            // Never negative-cache missing definitions or truncate a valid
            // response just because it cannot be retained.
            auto size=row.size()+schema.size();
            if (row.empty() || !maxEntries || size>maxBytes)
                return row;
            while (entries.size()>=maxEntries || size>maxBytes-bytes)
            {
                Erase(entries.find(recent.back()));
                ++counters.evictions;
            }
            recent.push_front(key);
            entries.emplace(key,Entry{std::move(schema),row,now,recent.begin()});
            bytes+=size;
            return row;
        }

        void Clear()
        {
            entries.clear();
            recent.clear();
            bytes=0;
            ++counters.invalidations;
        }

        void Configure(std::size_t count, Clock::duration age)
        {
            Clear();
            maxEntries=count;
            lifetime=age;
        }
        std::size_t Capacity() const { return maxEntries; }
        Clock::duration ExpireAfter() const { return lifetime; }

        Counters const& Stats() const { return counters; }
        std::size_t Size() const { return entries.size(); }
        std::size_t PayloadBytes() const { return bytes; }
    };
}
