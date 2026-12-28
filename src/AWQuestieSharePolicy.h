#pragma once
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace AWQuestie::Sharing
{
    enum class Mode { Default, No, Strategy, All };
    inline std::optional<Mode> Parse(std::string_view value)
    {
        if (value=="default") return Mode::Default;
        if (value=="no") return Mode::No;
        if (value=="strategy") return Mode::Strategy;
        if (value=="all") return Mode::All;
        return {};
    }
    inline char const* Name(Mode mode)
    {
        switch (mode)
        {
            case Mode::No: return "no";
            case Mode::Strategy: return "strategy";
            case Mode::All: return "all";
            default: return "default";
        }
    }
    inline bool Permits(Mode mode, bool strategy)
    { return mode==Mode::All || (mode==Mode::Strategy && strategy); }

    template<class Guid> struct Preferences
    {
        static inline std::mutex mutex;
        static inline std::map<Guid, Mode> values;
        static bool Set(Guid player, Mode mode)
        {
            std::lock_guard lock(mutex);
            if (mode==Mode::Default) { values.erase(player); return true; }
            if (values.size()>=256 && !values.contains(player)) return false;
            values.insert_or_assign(player, mode);
            return true;
        }
        static std::optional<Mode> Get(Guid player)
        {
            std::lock_guard lock(mutex);
            auto it=values.find(player);
            return it==values.end()?std::nullopt:std::optional(it->second);
        }
        static void Clear()
        {
            std::lock_guard lock(mutex);
            values.clear();
        }
    };

    using Clock=std::chrono::steady_clock;
    constexpr auto NativeGrace=std::chrono::milliseconds(500);
    constexpr auto OfferLifetime=std::chrono::seconds(5);
    constexpr std::size_t MaxOffers=128;

    template<class Guid> struct Offer
    {
        Guid bot, sharer;
        std::uint32_t quest;
        Clock::time_point observed;
    };

    // A native divider stores only a sharer GUID, not a quest ID. Keep the
    // latest actual details packet per recipient; competing quest dialogues
    // cancel it. Claim one at a time so accepting another quest cannot cause
    // a stale offer in a pre-drained batch to be accepted.
    template<class Guid> class Offers
    {
        std::mutex mutex;
        std::map<Guid,Offer<Guid>> pending;
        bool overflow=false;
    public:
        void Observe(Offer<Guid> offer)
        {
            std::lock_guard lock(mutex);
            if (overflow) return;
            if (pending.size()>=MaxOffers && !pending.contains(offer.bot))
            {
                pending.clear(); overflow=true; return;
            }
            pending.insert_or_assign(offer.bot,offer);
        }
        void Cancel(Guid bot)
        { std::lock_guard lock(mutex); pending.erase(bot); }
        void CancelRelated(Guid guid)
        {
            std::lock_guard lock(mutex);
            for (auto it=pending.begin();it!=pending.end();)
                if (it->first==guid || it->second.sharer==guid) it=pending.erase(it);
                else ++it;
        }
        void Clear()
        { std::lock_guard lock(mutex); pending.clear(); overflow=false; }
        std::pair<std::vector<Guid>,bool> Ready(Clock::time_point now)
        {
            std::lock_guard lock(mutex);
            std::vector<Guid> ids;
            if (overflow) { overflow=false; return {ids,true}; }
            for (auto it=pending.begin();it!=pending.end();)
            {
                if (now-it->second.observed>OfferLifetime) { it=pending.erase(it); continue; }
                if (now-it->second.observed>=NativeGrace) ids.push_back(it->first);
                ++it;
            }
            return {ids,false};
        }
        std::optional<Offer<Guid>> Claim(Guid bot, Clock::time_point now)
        {
            std::lock_guard lock(mutex);
            auto it=pending.find(bot);
            if (overflow || it==pending.end()) return {};
            auto age=now-it->second.observed;
            if (age<NativeGrace) return {};
            auto offer=it->second;
            pending.erase(it);
            if (age>OfferLifetime) return {};
            return offer;
        }
    };
}
