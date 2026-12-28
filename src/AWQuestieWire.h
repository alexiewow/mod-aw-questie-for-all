#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <span>

namespace AWQuestie
{
    enum class Message : std::uint8_t { Update = 1, Remove = 2, Snapshot = 12 };

    enum class ObjectiveType : std::uint8_t { Monster = 'm', Item = 'i' };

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

    // Questie-335 v5 subset for counted creature and item objective vectors.
    // Return a complete single-part addon message, including prefix and tab.
    class Wire
    {
    public:
        static std::string Encode(Message kind, std::uint32_t quest, std::uint32_t entity = 0,
            std::uint32_t done = 0, std::uint32_t required = 0,
            ObjectiveType type = ObjectiveType::Monster)
        {
            Objective objective{entity, done, required, type};
            return Encode(kind, quest, std::span<Objective const>(&objective, 1));
        }

        static constexpr std::size_t MaxObjectives = 10; // 4 NPC + 6 item slots

        static std::string Encode(Message kind, std::uint32_t quest, std::span<Objective const> objectives)
        {
            if (!quest || quest > 2147483646u)
                return {};
            if (kind != Message::Remove)
            {
                if (objectives.empty() || objectives.size() > MaxObjectives)
                    return {};
                for (auto const& objective : objectives)
                    if (!objective.entity || objective.entity > 2147483646u ||
                        !objective.required || objective.required > 65535 ||
                        objective.done > objective.required ||
                        (objective.type != ObjectiveType::Monster && objective.type != ObjectiveType::Item))
                        return {};
            }

            Wire w;
            w.Number(1); // Serializer's outer numeric key
            w.Map(4);
            w.Text("ver");    w.Text("9.6.0");
            w.Text("msgVer"); w.Number(5);
            w.Text("msgId");  w.Number(static_cast<std::uint8_t>(kind));
            switch (kind)
            {
                case Message::Snapshot:
                    // Packet 12, one quest and its complete flat objective vector.
                    w.Number(1);
                    w.Array(static_cast<std::uint8_t>(3 + 4 * objectives.size()));
                    w.Number(1); w.Number(quest);
                    w.Number(static_cast<std::uint32_t>(objectives.size()));
                    for (auto const& obj : objectives)
                    {
                        w.Number(obj.entity); w.Number(static_cast<std::uint8_t>(obj.type));
                        w.Number(obj.done); w.Number(obj.required);
                    }
                    break;
                case Message::Update:
                    w.Text("quest"); w.Map(2);
                    w.Text("id"); w.Number(quest);
                    w.Text("objectives"); w.Array(static_cast<std::uint8_t>(objectives.size()));
                    for (auto const& obj : objectives)
                    {
                        w.Map(5);
                        w.Text("id");  w.Number(obj.entity);
                        w.Text("typ"); w.Text(obj.type == ObjectiveType::Item ? "i" : "m");
                        w.Text("ful"); w.Number(obj.done);
                        w.Text("req"); w.Number(obj.required);
                        w.Text("fin"); w.Byte(obj.done == obj.required ? 17 : 16);
                    }
                    break;
                case Message::Remove:
                    w.Text("id"); w.Number(quest);
                    break;
                default:
                    return {};
            }
            if (w.bytes.size() > 255)
                return {};
            return w.bytes;
        }

        static std::string EncodeForDelivery(Message& kind, std::uint32_t quest,
            std::span<Objective const> objectives)
        {
            auto packet = Encode(kind, quest, objectives);
            if (packet.empty() && kind == Message::Update)
            {
                // Never split a quest into partial updates. The compact
                // full snapshot is understood by the same Questie receiver.
                auto compact = Encode(Message::Snapshot, quest, objectives);
                if (!compact.empty())
                {
                    kind = Message::Snapshot;
                    return compact;
                }
            }
            return packet;
        }

    private:
        std::string bytes = "questie\t";
        unsigned level = 0;

        // Stateful b89 alphabet. The three escaped characters use 123..125.
        void Byte(std::uint8_t value)
        {
            unsigned next = value / 86;
            if (level != next)
            {
                level = next;
                bytes.push_back(static_cast<char>('x' + level));
            }
            unsigned c = 33 + value % 86;
            bytes.push_back(static_cast<char>(c == 34 ? 123 : c == 39 ? 124 : c == 92 ? 125 : c));
        }

        void Map(std::uint8_t size)   { Byte(10); Byte(size); }
        void Array(std::uint8_t size) { Byte(20); Byte(size); }

        // Only short ASCII literals are used. The string itself bypasses b89.
        void Text(std::string_view literal)
        {
            Byte(7);
            Byte(static_cast<std::uint8_t>(literal.size()));
            bytes.append(literal);
        }

        void Number(std::uint32_t value)
        {
            if (value < 222)
            {
                Byte(static_cast<std::uint8_t>(32 + value));
                return;
            }
            unsigned width = value < 255 ? 1 : value < 65530 ? 2 : 4;
            Byte(width == 1 ? 12 : width == 2 ? 14 : 2);
            for (unsigned i = width; i > 0; --i)
                Byte(static_cast<std::uint8_t>(value >> ((i - 1) * 8)));
        }
    };
}
