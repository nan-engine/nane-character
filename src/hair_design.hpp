#pragma once

#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nane::hair {
using V = glm::vec3;
using Id = std::uint32_t;
enum class Zone : Id { scalp, brows, upper, lower, moustache, beard, sideburns, chin };
enum class Form : Id { swept, part, loose, ponytail, braid, bun, crop };
inline constexpr std::array zones{"scalp", "brows", "upper_lashes", "lower_lashes",
                                  "moustache", "beard", "sideburns", "chin"};
inline constexpr std::array forms{"swept", "part", "loose", "ponytail", "braid", "bun", "crop"};
inline constexpr std::array presets{"side_part", "brushed_back", "low_pony", "high_pony",
                                     "single_braid", "twin_braids", "waves", "top_knot", "crop", "buzz", "bare"};

// Points use millimetres relative to the midpoint of the eyes. +Y up, +Z forward.
// A per-guide path instead stores displacements from its attached root.
struct Edit {
    int guide = -1; // -1 selects roots inside the brush
    V center{};
    float radius = 20;
    V offset{};
    float at = 1;
    float scale = 1;
    float width = 1;
    bool pin = false;
    std::vector<V> path;
};

struct Layer {
    std::string id;
    Zone zone{};
    Form form{};
    bool enabled = true;
    bool texture_only = false;
    bool undercut = false;
    bool woven = false;
    int lanes = 1;
    int attached_fibers = 0;
    V color{.205F,.154F,.129F}, tip{.45F,.27F,.14F};
    float dye = 0;
    float density = 1;
    float length = 80;
    float thickness = 75;
    float width = 1;
    float lift = 14;
    float sweep = 0;
    float part = 0;
    float curl = 0;
    float turns = 1;
    float clump = .55F;
    float flyaways = .13F;
    float hairline = 0;
    float stiffness = .65F;
    float gravity = 1;
    float tie = -.4F;
    float radius = 16;
    float pitch = 52;
    float whorl = .45F;
    float fade = 12;
    V lower{-500}, upper{500};
    std::vector<V> path;
    std::vector<Edit> edits;
};

struct Design {
    Id seed = 42;
    int steps = 16;
    int quality = 1;
    bool collisions = true;
    bool surface_only = false;
    bool tressfx = false;
    int tressfx_points = 0;
    int followers = 1;
    int fibers = 0;
    float fiber_distance = 2;
    float wind = 0;
    float damping = .19F;
    float simulation_distance = 6;
    float relief = 1.1F;
    std::vector<Layer> layers;
    [[nodiscard]] bool controls(Zone zone) const noexcept;
    [[nodiscard]] bool facial_beard() const noexcept;
};

struct BakeStats {
    Id guides{}, particles{}, contacts{}, projected_fibers{}, vertices{}, triangles{}, surface_triangles{};
    Id face_vertices{}, moving_guides{}, followers{}, moving_points{}, runtime_fibers{}, attached_fibers{}, colliders{};
    Id atlas_width{}, atlas_height{}, surface_width{}, surface_height{};
    std::uint64_t texture_bytes{};
    float max_stretch{};
};

[[nodiscard]] Layer defaults(Zone zone);
[[nodiscard]] Design preset(std::string_view name);
[[nodiscard]] nlohmann::json describe(const Design&);
[[nodiscard]] Design read_design(const nlohmann::json&);
[[nodiscard]] nlohmann::json schema();
} // namespace nane::hair
