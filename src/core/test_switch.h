#pragma once
// Faults that a test puts back on purpose, to show that a check sees them. A check without a switch that turned it red
// is not proven. Only test and trial programs are built with AMR_TEST_SWITCHES, and the link of a release that holds one
// of these names fails (tools/refuse_test_switches.cmake).
#ifdef AMR_TEST_SWITCHES
#include <string_view>
#include <utility>

namespace amr::test_switch {

// collision.cpp: each triangle of a hull decides alone whether a box inside may leave.
inline bool exit_per_triangle = false;

// False: there is no switch of this name.
inline bool set(std::string_view name) {
    for (const auto& [known, on] : {std::pair<std::string_view, bool*>{"exit_per_triangle", &exit_per_triangle}})
        if (name == known) return *on = true;
    return false;
}

}  // namespace amr::test_switch
#endif
