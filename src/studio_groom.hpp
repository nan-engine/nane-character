#pragma once
#include "hair_simulation.hpp"
#include "hair_rendering.hpp"

namespace nane {
struct StudioGroom {
    static constexpr std::array lights{"studio","portrait","rim"};
    std::array<glm::vec3,3> light_positions{};
    std::array<float,3> light_powers{};
    float initial_ev{}, light_yaw{};
    float lens_fov=34.F;
    HairRenderSettings original_display{};
    int lighting{};
    hair::Design design;
    std::optional<hair::Simulation> result;
    std::vector<hair::Design> undo,redo;
    std::uint64_t revision{};
    int selected=0,guide=-1;
    bool overlay=true,dirty=false,review_current=false;
    bool was_paused{},was_bind{},was_quad{},ask_close{};
    bool solo=false,auto_fit=true,simulation_panel=false;
    hair::Edit adjustment;
    std::optional<hair::Design> before_drag;
    std::string error;
    void change(hair::Design d);
};
} // namespace nane
