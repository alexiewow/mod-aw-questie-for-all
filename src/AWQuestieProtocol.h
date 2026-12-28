#pragma once
// QFA.5a: bounded read-only transport; no mutation requests.
#include <algorithm>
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
    enum class RequestType { Hello, Resync };
    struct Request { RequestType type; std::string nonce; };
    inline std::optional<Request> Parse(std::string_view msg)
    {
        if (!msg.starts_with(Prefix)) return {};
        msg.remove_prefix(Prefix.size());
        RequestType type;
        if (msg.starts_with("HELLO\t")) { type = RequestType::Hello; msg.remove_prefix(6); }
        else if (msg.starts_with("RESYNC\t")) { type = RequestType::Resync; msg.remove_prefix(7); }
        else return {};
        if (msg.empty() || msg.size() > 24) return {};
        for (char c : msg)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_')) return {};
        return Request{type, std::string(msg)};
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
            if (pending.size() < MaxPending || pending.contains(guid))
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
        std::uint32_t seq, bool full)
    {
        if (payload.size() > MaxBytes) return {};
        auto count = (payload.size() + ChunkSize - 1) / ChunkSize;
        auto key = std::to_string(epoch) + "\t" + std::to_string(seq) + "\t";
        std::vector<std::string> result;
        result.push_back(std::string(Prefix) + "BEGIN\t" + key + (full ? "F\t" : "D\t") + std::to_string(count));
        for (std::size_t i = 0; i < count; ++i)
            result.push_back(std::string(Prefix) + "CHUNK\t" + key + std::to_string(i+1) + "\t" + payload.substr(i*ChunkSize, ChunkSize));
        result.push_back(std::string(Prefix) + "END\t" + key + std::to_string(count));
        return result;
    }
}
