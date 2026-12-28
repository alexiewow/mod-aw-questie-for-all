#pragma once

#include <string_view>

namespace AWQuestie
{
    // Narrow reader for the pinned Questie b89 full-log request only. The
    // actual serializer emits a three-field map in arbitrary Lua pairs order.
    // No recursion, allocations, general deserialization or client quest data.
    class FullLogRequest
    {
    public:
        static bool Matches(std::string_view wire)
        {
            if (!wire.starts_with("questie\t") || wire.size() > 255)
                return false;
            FullLogRequest r(wire.substr(8));
            if (r.Byte() != 33 || r.Byte() != 10 || r.Byte() != 3)
                return false;
            unsigned seen = 0;
            for (unsigned i = 0; i < 3; ++i)
            {
                auto key = r.Text();
                unsigned flag = 0;
                if (key == "msgId")
                {
                    flag = 1;
                    if (r.Byte() != 32 + 11) return false;
                }
                else if (key == "msgVer")
                {
                    flag = 2;
                    if (r.Byte() != 32 + 5) return false;
                }
                else if (key == "ver")
                {
                    flag = 4;
                    if (!Version(r.Text())) return false;
                }
                else return false;
                if (seen & flag) return false;
                seen |= flag;
            }
            return seen == 7 && r.bytes.empty();
        }

    private:
        explicit FullLogRequest(std::string_view body) : bytes(body) {}
        std::string_view bytes;
        unsigned level = 0;

        int Raw()
        {
            if (bytes.empty()) return -1;
            unsigned char c = bytes.front();
            bytes.remove_prefix(1);
            return c;
        }
        int Byte()
        {
            int c = Raw();
            if (c >= 'x' && c <= 'z')
            {
                level = c - 'x';
                c = Raw();
            }
            if (c == 123) c = 34;
            else if (c == 124) c = 39;
            else if (c == 125) c = 92;
            else if (c < 33 || c > 118 || c == 34 || c == 39 || c == 92) return -1;
            unsigned value = level * 86 + c - 33;
            return value <= 255 ? static_cast<int>(value) : -1;
        }
        std::string_view Text()
        {
            if (Byte() != 7) return {};
            int n = Byte();
            if (n <= 0 || static_cast<unsigned>(n) > bytes.size()) return {};
            auto value = bytes.substr(0, n);
            bytes.remove_prefix(n);
            return value;
        }
        static bool Version(std::string_view text)
        {
            // GetAddonVersionInfo supplies three numeric components, not
            // the advertised addon suffix. Limit all component lengths.
            unsigned dots = 0, digits = 0;
            for (char c : text)
            {
                if (c == '.')
                {
                    if (!digits || ++dots > 2) return false;
                    digits = 0;
                }
                else if (c < '0' || c > '9' || ++digits > 5) return false;
            }
            return dots == 2 && digits > 0;
        }
    };
}
