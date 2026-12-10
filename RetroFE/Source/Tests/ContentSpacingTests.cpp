#include "../Graphics/ContentSpacing.h"
#include <cmath>
#include <cstdlib>
#include <iostream>

static void near(float a, float b) { if (std::abs(a - b) > .001f) std::abort(); }
int main() {
    using ContentSpacing::arrange;
    const std::vector<float> widths{35, 108, 130, 96};
    const std::vector<float> origins{.5f, .5f, .5f, .5f};
    auto p = arrange(widths, origins, 1, 960, 40);
    near(p[1], 960);
    for (size_t i = 1; i < p.size(); ++i)
        near((p[i] - widths[i] / 2) - (p[i-1] + widths[i-1] / 2), 40);
    const std::vector<float> mixed{0, 1, .25f, .5f};
    p = arrange(widths, mixed, 2, 540, 12);
    near(p[2], 540);
    for (size_t i = 1; i < p.size(); ++i)
        near((p[i] - mixed[i]*widths[i]) - (p[i-1] + (1-mixed[i-1])*widths[i-1]), 12);
    near(arrange({35}, {.5f}, 0, 960, 40)[0], 960);
    if (!arrange({}, {}, 0, 0, 0).empty()) std::abort();
    if (!arrange({35}, {}, 0, 0, 0).empty()) std::abort();
    // Equal text gaps must not regress to equal centre distances.
    p = arrange(widths, origins, 1, 960, 40);
    if (std::abs((p[1]-p[0]) - (p[2]-p[1])) < 1) std::abort();
    std::cout << "Content spacing geometry passed\n";
}
