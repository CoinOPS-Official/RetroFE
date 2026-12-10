#pragma once
#include <cstddef>
#include <vector>

namespace ContentSpacing {
// Coordinates refer to each item's origin, not necessarily its centre.
inline std::vector<float> arrange(const std::vector<float>& sizes,
    const std::vector<float>& origins, std::size_t selected, float anchor, float gap) {
    if (sizes.empty() || sizes.size() != origins.size() || selected >= sizes.size()) return {};
    std::vector<float> positions(sizes.size());
    positions[selected] = anchor;
    for (std::size_t i = selected + 1; i < sizes.size(); ++i)
        positions[i] = positions[i - 1] + (1 - origins[i - 1]) * sizes[i - 1]
            + gap + origins[i] * sizes[i];
    for (std::size_t i = selected; i > 0; --i)
        positions[i - 1] = positions[i] - origins[i] * sizes[i]
            - gap - (1 - origins[i - 1]) * sizes[i - 1];
    return positions;
}
}
