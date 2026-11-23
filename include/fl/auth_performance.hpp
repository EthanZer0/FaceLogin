#pragma once
#include "base.hpp"
#include <initializer_list>

namespace fl::auth
{
// All children report durations, so their clocks do not need synchronization.
inline Json TimingFields(const Json &input, std::initializer_list<const char *> fields)
{
    Json result = Json::object();
    if (!input.is_object())
        return result;
    for (auto field : fields)
        if (auto it = input.find(field); it != input.end() && it->is_number())
        {
            const double value = it->get<double>();
            if (std::isfinite(value) && value >= 0 && value <= 120000)
                result[field] = value;
        }
    return result;
}

inline ULONGLONG Elapsed(ULONGLONG start, ULONGLONG end = GetTickCount64()) noexcept
{
    return start && end >= start ? end - start : 0;
}
} // namespace fl::auth
