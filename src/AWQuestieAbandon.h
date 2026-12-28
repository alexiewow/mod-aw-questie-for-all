#pragma once
#include <string_view>

namespace AWQuestie::Abandon
{
    enum class Policy { No, Controlled, All, Invalid };
    inline Policy Parse(std::string_view value)
    {
        if (value=="no") return Policy::No;
        if (value=="controlled") return Policy::Controlled;
        if (value=="all") return Policy::All;
        return Policy::Invalid;
    }
    inline char const* Name(Policy policy)
    {
        switch (policy)
        {
            case Policy::No: return "no";
            case Policy::Controlled: return "controlled";
            case Policy::All: return "all";
            default: return "invalid (disabled)";
        }
    }
    constexpr unsigned Capability=1;
}
