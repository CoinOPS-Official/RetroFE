#include "../Control/ControllerSlots.h"
#include <iostream>
#include <string_view>

int main() {
    // Synthetic paths use the path fallback. Leave persistence disabled.
    ControllerSlots slots;
    std::array<unsigned, ControllerSlots::Count> occupied{};
    auto require = [](bool ok, const char* description) {
        if (!ok) {
            std::cerr << description << '\n';
            std::exit(EXIT_FAILURE);
        }
    };
    auto rejected = [&](const char* path, std::string_view reason) {
        auto result = slots.claimWithReason(path, occupied);
        require(result.slot == ControllerSlots::Count, "Unexpected slot allocation");
        require(result.error && std::string_view(result.error).find(reason) != std::string_view::npos,
                "Missing or misleading rejection reason");
    };

    for (unsigned i = 0; i < ControllerSlots::Count; ++i) {
        const auto path = "pad-" + std::to_string(i);
        auto result = slots.claimWithReason(path.c_str(), occupied);
        require(result.slot == i && !result.error, "Unexpected initial assignment");
        occupied[i] = i + 1;
        if (i == 0) rejected("pad-0", "identity");
    }
    rejected("new-pad", "occupied");
    for (unsigned i = 0; i < ControllerSlots::Count; ++i) {
        slots.release(i);
        occupied[i] = 0;
    }
    rejected("new-pad", "reservations");
    for (unsigned i = ControllerSlots::Count; i-- > 0;) {
        const auto path = "pad-" + std::to_string(i);
        require(slots.claim(path.c_str(), occupied) == i, "Returning player lost their seat");
        occupied[i] = i + 1;
    }
}
