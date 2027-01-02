#pragma once
#include "AWQuestieSharePolicy.h"
// Bounded catalogue transport and explicitly targeted mutation requests.
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace AWQuestie::Protocol
{
    constexpr std::size_t MaxClients = 256, MaxPending = 256, ChunkSize = 160, MaxChunks = 512;
    constexpr std::size_t MaxBytes = ChunkSize * MaxChunks;
    inline constexpr std::string_view Prefix = "AWQ\t1\t";
    inline std::string WirePrefix(unsigned version)
    { return version == 3 ? "AWQ\t3\t" : version == 2 ? "AWQ\t2\t" : std::string(Prefix); }
    enum class RequestType { Hello, Resync, Meta, Policy, Abandon, MetaBatch, QuestRequest, ShareReply, Presence, Synch };
    struct AbandonTarget
    {
        std::string guid;
        std::uint64_t token=0, revision=0;
    };
    constexpr std::size_t MaxAbandonTargets=4;
    constexpr auto OperationLifetime=std::chrono::seconds(15);
    inline bool Decimal(std::string_view value,std::uint64_t& result)
    {
        if (value.empty() || value.size()>20 || value.front()=='0') return false;
        auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),result);
        return error==std::errc{} && end==value.data()+value.size() && result!=0;
    }
    inline std::optional<std::vector<std::string_view>> Fields(std::string_view value,char delim,std::size_t count)
    {
        std::vector<std::string_view> fields;
        for (;;)
        {
            if (fields.size()==count) return {};
            auto pos=value.find(delim);
            fields.push_back(value.substr(0,pos));
            if (pos==std::string_view::npos) break;
            value.remove_prefix(pos+1);
        }
        return fields.size()==count ? std::optional(std::move(fields)) : std::nullopt;
    }
    enum class HumanShare { No, Ask, Always };
    struct Request
    {
        RequestType type;
        std::string nonce;
        unsigned version=1;
        std::uint32_t quest=0;
        Sharing::Mode policy=Sharing::Mode::Default;
        std::uint64_t epoch=0, operation=0;
        std::vector<AbandonTarget> targets{};
        bool management=false;
        std::chrono::steady_clock::time_point received=std::chrono::steady_clock::now();
        // META_BATCH is a read, correlated separately from operation IDs.
        bool partyOnly=false;
        std::vector<std::uint32_t> ids{};
        bool questManagement=false;
        HumanShare humanShare=HumanShare::No;
        bool approved=false;
        bool synch=false, synchStatus=false, synchDetails=false, mesh=false;
        std::uint32_t sequence=0;
        std::string mask{};
        std::string meshSource{};
    };
    inline bool IsHandshake(RequestType type)
    { return type==RequestType::Hello || type==RequestType::Resync; }
    // Never displace an already queued operation with a read or a second
    // operation. Handshake supersedes it; the old epoch becomes unusable.
    inline bool KeepPending(Request const& old, Request const& incoming)
    {
        if (incoming.type==RequestType::Presence && old.type!=RequestType::Presence) return true;
        if (IsHandshake(old.type) && !IsHandshake(incoming.type)) return true;
        if ((old.type==RequestType::Abandon || old.type==RequestType::QuestRequest || old.type==RequestType::ShareReply || old.type==RequestType::Synch) && !IsHandshake(incoming.type)) return true;
        return old.type==RequestType::Policy && (incoming.type==RequestType::Meta || incoming.type==RequestType::MetaBatch);
    }
    inline std::optional<Request> Parse(std::string_view msg)
    {
        if (msg.size()>240) return {};
        unsigned version = msg.starts_with("AWQ\t3\t") ? 3 : msg.starts_with("AWQ\t2\t") ? 2 : 1;
        if (!msg.starts_with(WirePrefix(version))) return {};
        msg.remove_prefix(Prefix.size());
        bool meshCommand=msg.starts_with("MESH\t");
        RequestType type;
        if (msg.starts_with("HELLO\t")) { type = RequestType::Hello; msg.remove_prefix(6); }
        else if (msg.starts_with("RESYNC\t")) { type = RequestType::Resync; msg.remove_prefix(7); }
        else if (version == 2 && msg.starts_with("META\t")) { type = RequestType::Meta; msg.remove_prefix(5); }
        else if (version == 3 && msg.starts_with("META_BATCH\t")) { type = RequestType::MetaBatch; msg.remove_prefix(11); }
        else if (version >= 2 && msg.starts_with("POLICY\t")) { type = RequestType::Policy; msg.remove_prefix(7); }
        else if (version >= 2 && msg.starts_with("ABANDON\t")) { type = RequestType::Abandon; msg.remove_prefix(8); }
        else if (version==3 && msg.starts_with("REQUEST\t")) { type=RequestType::QuestRequest; msg.remove_prefix(8); }
        else if (version==3 && msg.starts_with("SHARE_REPLY\t")) { type=RequestType::ShareReply; msg.remove_prefix(12); }
        else if (version==3 && msg.starts_with("PRESENCE\t")) { type=RequestType::Presence; msg.remove_prefix(9); }
        else if (version==3 && msg.starts_with("MESH\t")) { type=RequestType::Synch; msg.remove_prefix(5); }
        else if (version==3 && msg.starts_with("SYNCH\t")) { type=RequestType::Synch; msg.remove_prefix(6); }
        else return {};
        bool synch=false, synchStatus=false, synchDetails=false, mesh=false;
        std::uint32_t sequence=0;
        std::string mask;
        bool management=false,questManagement=false,approved=false;
        HumanShare humanShare=HumanShare::No;
        if (version==3 && type==RequestType::Hello)
        {
            auto fields=Fields(msg,'\t',3);
            if (fields && ((*fields)[1]=="MANAGE" || (*fields)[1]=="MANAGE2" || (*fields)[1]=="MANAGE3" || (*fields)[1]=="MANAGE4" || (*fields)[1]=="MANAGE5"))
            {
                auto mode=(*fields)[2];
                if (mode=="ask") humanShare=HumanShare::Ask;
                else if (mode=="always") humanShare=HumanShare::Always;
                else if (mode!="no") return {};
                management=questManagement=true;
                synch=(*fields)[1]!="MANAGE";
                mesh=(*fields)[1]=="MANAGE5";
                synchDetails=(*fields)[1]=="MANAGE4" || mesh;
                synchStatus=(*fields)[1]=="MANAGE3" || synchDetails;
                msg=(*fields)[0];
            }
        }
        // Opt in to capability-bearing catalogue rows. Older v2 clients
        // continue to receive the existing zero capability mask.
        if (version>=2 && type==RequestType::Hello && msg.ends_with("\tABANDON"))
        {
            management=true;
            msg.remove_suffix(8);
        }
        std::uint32_t quest = 0;
        std::uint64_t epoch=0,operation=0;
        std::vector<AbandonTarget> targets;
        bool partyOnly=false;
        std::vector<std::uint32_t> ids;
        if (type==RequestType::MetaBatch)
        {
            auto fields=Fields(msg,'\t',4);
            if (fields && (*fields)[3]=="PARTY_ONLY") partyOnly=true;
            else
            {
                fields=Fields(msg,'\t',5);
                if (!fields || (*fields)[3]!="IDS") return {};
                auto rest=(*fields)[4];
                std::set<std::uint32_t> seen;
                for (;;)
                {
                    auto sep=rest.find(',');
                    std::uint64_t id=0;
                    if (!Decimal(rest.substr(0,sep),id) || id>UINT32_MAX) return {};
                    if (seen.insert(static_cast<std::uint32_t>(id)).second)
                        ids.push_back(static_cast<std::uint32_t>(id));
                    if (sep==std::string_view::npos) break;
                    rest.remove_prefix(sep+1);
                }
            }
            if (!Decimal((*fields)[1],epoch) || !Decimal((*fields)[2],operation)) return {};
            msg=(*fields)[0];
        }
        if (type==RequestType::Abandon || type==RequestType::QuestRequest)
        {
            auto fields=Fields(msg,'\t',5);
            if (!fields) return {};
            std::uint64_t id=0;
            if (!Decimal((*fields)[1],epoch) || !Decimal((*fields)[2],operation) ||
                !Decimal((*fields)[3],id) || id>UINT32_MAX) return {};
            quest=static_cast<std::uint32_t>(id);
            auto rest=(*fields)[4];
            std::set<std::string> seen;
            for (;;)
            {
                if (targets.size()==MaxAbandonTargets) return {};
                auto sep=rest.find(',');
                auto target=Fields(rest.substr(0,sep),':',3);
                AbandonTarget t;
                std::uint64_t guid=0;
                if (!target || !Decimal((*target)[0],guid) || !Decimal((*target)[1],t.token) ||
                    !Decimal((*target)[2],t.revision)) return {};
                t.guid=std::string((*target)[0]);
                if (!seen.insert(t.guid).second) return {};
                targets.push_back(std::move(t));
                if (sep==std::string_view::npos) break;
                rest.remove_prefix(sep+1);
            }
            if (type==RequestType::QuestRequest && targets.size()!=1) return {};
            msg=(*fields)[0];
        }
        if (type==RequestType::Synch)
        {
            auto fields=Fields(msg,'\t',5);
            std::uint64_t seq=0;
            if (!fields || !Decimal((*fields)[1],epoch) || !Decimal((*fields)[2],operation) ||
                !Decimal((*fields)[3],seq) || seq>UINT32_MAX) return {};
            auto bits=(*fields)[4];
            if (bits.empty() || bits.size()>(meshCommand?125:50) || bits.find_first_not_of("0123456789abcdef")!=std::string_view::npos)
                return {};
            sequence=static_cast<std::uint32_t>(seq); mask=bits; msg=(*fields)[0];
        }
        if (type==RequestType::Presence)
        {
            auto fields=Fields(msg,'\t',2);
            if (!fields || !Decimal((*fields)[1],epoch)) return {};
            msg=(*fields)[0];
        }
        if (type==RequestType::ShareReply)
        {
            auto fields=Fields(msg,'\t',4);
            if (!fields || !Decimal((*fields)[1],epoch) || !Decimal((*fields)[2],operation) ||
                ((*fields)[3]!="yes" && (*fields)[3]!="no")) return {};
            approved=(*fields)[3]=="yes";
            msg=(*fields)[0];
        }
        Sharing::Mode policy=Sharing::Mode::Default;
        if (type == RequestType::Policy)
        {
            auto tab=msg.find('\t');
            if (tab==std::string_view::npos) return {};
            auto mode=Sharing::Parse(msg.substr(tab+1));
            if (!mode) return {};
            policy=*mode;
            msg=msg.substr(0,tab);
        }
        if (type == RequestType::Meta)
        {
            auto tab = msg.find('\t');
            if (tab == std::string_view::npos) return {};
            auto id = msg.substr(tab+1);
            auto [end, error] = std::from_chars(id.data(), id.data()+id.size(), quest);
            if (id.empty() || id.size() > 10 || error != std::errc{} || end != id.data()+id.size() || !quest) return {};
            msg = msg.substr(0, tab);
        }
        if (msg.empty() || msg.size() > 24) return {};
        for (char c : msg)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_')) return {};
        Request req{type, std::string(msg), version, quest, policy, epoch, operation, std::move(targets), management};
        req.questManagement=questManagement; req.humanShare=humanShare; req.approved=approved;
        req.partyOnly=partyOnly;
        req.ids=std::move(ids);
        req.synch=synch; req.synchStatus=synchStatus; req.synchDetails=synchDetails; req.mesh=mesh || meshCommand; req.sequence=sequence; req.mask=std::move(mask);
        return req;
    }
    template<class Guid> struct Inbox
    {
        static inline std::mutex mutex;
        static inline std::map<Guid, Request> pending;
        static inline std::set<Guid> resets;
        static void Login(Guid guid)
        {
            std::lock_guard lock(mutex);
            pending.erase(guid);
            if (resets.size() < MaxPending) resets.insert(guid);
        }
        static void Push(Guid guid, Request req)
        {
            std::lock_guard lock(mutex);
            auto it = pending.find(guid);
            if (it != pending.end() && KeepPending(it->second,req)) return;
            if (pending.size() < MaxPending || it != pending.end())
                pending.insert_or_assign(guid, std::move(req));
        }
        static auto Take()
        {
            std::lock_guard lock(mutex);
            std::map<Guid, Request> batch;
            batch.swap(pending);
            std::set<Guid> logins;
            logins.swap(resets);
            return std::make_pair(std::move(batch), std::move(logins));
        }
    };

    inline std::string Hex(std::string_view text)
    {
        constexpr char digits[] = "0123456789abcdef";
        std::string result;
        for (unsigned char c : text)
        {
            result += digits[c >> 4];
            result += digits[c & 15];
        }
        return result;
    }
    template<class G> std::string GuidText(G guid)
    {
        // Simulated adapter uses an integer; the core uses ObjectGuid.
        if constexpr (requires { guid.GetRawValue(); }) return std::to_string(guid.GetRawValue());
        else return std::to_string(guid);
    }
    // Each record is key=value; key and value must be delimiter-safe. Delta
    // removals are key=; records are separated by |. Chunk splits are opaque.
    using Records = std::map<std::string, std::string>;
    inline std::optional<std::string> Serialize(Records const& current, Records const& previous, bool full)
    {
        std::string payload;
        auto append = [&](std::string const& key, std::string const& value)
        {
            if (payload.size() + key.size() + value.size() + 2 > MaxBytes) return false;
            payload += key + "=" + value + "|";
            return true;
        };
        if (!full)
            for (auto const& [key, value] : previous)
                if (!current.contains(key) && !append(key, "")) return {};
        for (auto const& [key, value] : current)
        {
            auto old = previous.find(key);
            if ((full || old == previous.end() || old->second != value) && !append(key, value)) return {};
        }
        return payload;
    }
    inline std::vector<std::string> Frame(std::string const& payload, std::uint64_t epoch,
        std::uint32_t seq, bool full, unsigned version = 1)
    {
        if (payload.size() > MaxBytes) return {};
        auto count = (payload.size() + ChunkSize - 1) / ChunkSize;
        auto key = std::to_string(epoch) + "\t" + std::to_string(seq) + "\t";
        std::vector<std::string> result;
        result.push_back(WirePrefix(version) + "BEGIN\t" + key + (full ? "F\t" : "D\t") + std::to_string(count));
        for (std::size_t i = 0; i < count; ++i)
            result.push_back(WirePrefix(version) + "CHUNK\t" + key + std::to_string(i+1) + "\t" + payload.substr(i*ChunkSize, ChunkSize));
        result.push_back(WirePrefix(version) + "END\t" + key + std::to_string(count));
        return result;
    }

    // Observations are not quest state. Core hooks may be bypassed; only
    // live slot disappearance/reappearance or a real event changes identity.
    enum class QuestEvent : unsigned { Accepted, Rewarded, Abandoned, SessionChanged };
    template<class Guid> struct EventInbox
    {
        struct Event { Guid guid; std::uint32_t quest; QuestEvent kind; };
        static inline std::mutex mutex;
        static inline std::vector<Event> events;
        static inline bool overflow = false;
        static void Push(Guid guid, std::uint32_t quest, QuestEvent kind)
        {
            std::lock_guard lock(mutex);
            if (events.size() < 1024) events.push_back({guid, quest, kind});
            else overflow = true;
        }
        static auto Take()
        {
            std::lock_guard lock(mutex);
            std::vector<Event> batch;
            batch.swap(events);
            bool lost = overflow;
            overflow = false;
            return std::make_pair(std::move(batch), lost);
        }
    };

    struct Instances
    {
        struct Instance
        {
            std::uint64_t token, revision;
            std::string value;
            bool changed = false;
            unsigned removal = 0; // unknown / rewarded / abandoned
        };
        std::uint64_t next = 0;
        std::map<std::string, Instance> tracked;
        void Note(std::string const& key, QuestEvent event)
        {
            auto it = tracked.find(key);
            if (it == tracked.end()) return;
            it->second.changed = true;
            if (event != QuestEvent::Accepted)
                it->second.removal = static_cast<unsigned>(event);
        }
        // Only call when starting a transaction; in-flight state remains frozen.
        // R rows last one transaction and are subsequently deleted, not history.
        void Enrich(Records& rows)
        {
            for (auto it = tracked.begin(); it != tracked.end(); )
            {
                if (!rows.contains(it->first) || it->second.changed)
                {
                    auto const& old = it->second;
                    rows["R"+it->first.substr(1)] = std::to_string(old.token)+","+
                        std::to_string(old.revision)+","+std::to_string(old.removal);
                    it = tracked.erase(it);
                }
                else ++it;
            }
            for (auto& [key, value] : rows)
            {
                if (!key.starts_with("Q")) continue;
                auto it = tracked.find(key);
                if (it == tracked.end())
                    it = tracked.emplace(key, Instance{++next, 1, value}).first;
                else if (value != it->second.value)
                {
                    ++it->second.revision;
                    it->second.value = value;
                }
                auto const& current = it->second;
                value = std::to_string(current.token)+","+std::to_string(current.revision)+","+value;
            }
        }
    };
}
