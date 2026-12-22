#pragma once

#include "soma_animation.hpp"
#include <nlohmann/json.hpp>
#include <imgui.h>
#include <deque>
#include <optional>

namespace nane {
class CharacterStudioShell;
class ICharacterStudioTool;
struct CharacterToolFrameActions;

struct StudioSoma {
    using Json = nlohmann::json;
    struct State {
        soma::Document doc;
        // Extended tracks are already retimed in the saved bake. Replay edits
        // only against the immutable clip opened in the current session.
        std::vector<soma::TimeEdit> extra_timing;
        int layer{}, goal{-1};
        std::uint64_t revision{};
    };
    State state;
    std::deque<State> undo, redo;
    std::uint64_t serial{}, saved{};
    soma::Result result;
    AnimationClip source;
    std::string label, saved_label, message, error;
    std::array<char, 128> name{}, rename{}, event_name{"reload"}, payload{};
    bool compare{}, show_rig{true}, path{true}, show_balance{}, ghost{}, ask_close{}, exit{}, follow{true};
    bool dragging{}, original_four{};
    enum class Drag { none, joint_key, goal_key, fade_key, event };
    Drag key_drag{};
    int drag_index{-1};
    float previous_time{}, play_rate{1}, key_time{}, timeline_start{}, zoom{1};
    glm::vec3 drag_position{}, drag_start{}, camera_offset{};
    glm::quat drag_rotation{1, 0, 0, 0};
    ImVec2 mouse_start{};
    int joint{}, tool{}, page{}, event_kind{}, mask{}, range_start{}, range_end{};
    int curve{}, curve_frame{-1}, radius{}, new_last{-1};
    int hand{}, last_visible_layer{-1};
    std::array<int, soma::full_joints> render_index{};
    int hand_focus{-1};
    int loop_frames{8};
    bool keep_turn{true};
    float curl{.7f}, spread{};
    float curve_min{}, curve_max{};
    bool graph{};
    float mm{1}, degrees{.35f}, fade{.2f}, turn{};
    glm::vec2 velocity{0, 1.5f};
    std::string incoming;
    std::optional<BoneLocalTransform> clipboard;
    std::optional<Json> pending;
    unsigned gesture{}, last_gesture{};
    bool dirty() const noexcept { return state.revision != saved; }
    const AnimationClip& playing() const noexcept { return compare ? source : result.clip; }
    void open(CharacterStudioShell&, const Json&);
    void close(CharacterStudioShell&);
    void tick(CharacterStudioShell&, float dt);
    void focus_hand(CharacterStudioShell&, int side);
    void track_camera(CharacterStudioShell&);
    void seek(CharacterStudioShell&, int frame);
    void change(CharacterStudioShell&, const Json&, unsigned group = 0);
    static Json tool_schema();
    Json inspect(const CharacterStudioShell&, const Json&) const;
    Json summary(const CharacterStudioShell&) const;
    void draw(CharacterStudioShell&, ICharacterStudioTool&, CharacterToolFrameActions&);
    void overlay(CharacterStudioShell&, ImVec2 min, ImVec2 max, bool hovered);
    void layers(CharacterStudioShell&);
    void inspector(CharacterStudioShell&);
    void timeline(CharacterStudioShell&);
    void curves(CharacterStudioShell&, float left, float top, float width, float height, float visible);
    void queue(Json command, unsigned group = 0);
};
} // namespace nane
