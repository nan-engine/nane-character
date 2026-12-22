#include "character_studio_shell.hpp"
#include "studio_widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nane {
namespace {
using V = glm::vec3;
using Q = glm::quat;
using Json = nlohmann::json;
constexpr auto amber = IM_COL32(247, 180, 82, 255);
constexpr auto cyan = IM_COL32(77, 194, 241, 255);
constexpr auto mint = IM_COL32(87, 211, 164, 255);
constexpr auto red = IM_COL32(247, 101, 89, 255);
constexpr auto white = IM_COL32(224, 231, 235, 255);
constexpr auto subdued = IM_COL32(144, 152, 162, 255);
constexpr auto ink = IM_COL32(12, 14, 16, 220);
constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove
                       | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
void place(float x, float y, float w, float h) {
    ImGui::SetNextWindowPos({x, y});
    ImGui::SetNextWindowSize({std::max(1.f, w), std::max(1.f, h)});
}
void hint(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
}
bool button(const char* label, bool active = false, ImVec2 size = {}) {
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.08f, .29f, .41f, 1});
    const bool clicked = ImGui::Button(label, size);
    if (active) ImGui::PopStyleColor();
    return clicked;
}
bool vector3(const char* label, V& v, float step, const char* format = "%.3f") {
    ImGui::TextDisabled("%s", label);
    ImGui::SetNextItemWidth(-1);
    ImGui::PushID(label);
    const bool changed = ImGui::DragFloat3("##xyz", &v.x, step, 0, 0, format);
    ImGui::PopID();
    return changed;
}
Json xyz(V v) {
    return {v.x, v.y, v.z};
}
void point(ImDrawList& dl, ImVec2 xy, ImU32 color, float r) {
    dl.AddCircleFilled(xy, r + 1.5f, ink);
    dl.AddCircleFilled(xy, r, color);
}
bool effector(int b) {
    return std::ranges::find(soma::ends, b) != soma::ends.end();
}
bool active_ik(const StudioSoma& e) {
    const auto& goals = e.state.doc.layers[e.state.layer].goals;
    const auto i = e.state.goal;
    return e.tool == 1 && i >= 0 && i < int(goals.size()) && goals[i].joint == e.joint;
}
void select(StudioSoma& e, int n) {
    e.state.layer = n;
    e.state.goal = -1;
    std::snprintf(e.rename.data(), e.rename.size(), "%s", e.state.doc.layers[n].name.c_str());
}
void pick(StudioSoma& e, int b) {
    e.joint = b;
    auto& d = e.state.doc;
    const auto& current = d.layers[e.state.layer];
    const auto named_group = std::ranges::find(soma::groups, current.name) != std::end(soma::groups)
                             || current.name == "Left fingers" || current.name == "Right fingers"
                             || current.name == "End joints";
    if (named_group && !current.additive) {
        int index = -1;
        for (int i = 0; i < int(d.layers.size()); ++i) {
            const auto& l = d.layers[i];
            if (std::ranges::find(l.tracks, b, &BoneAnimationTrack::bone_index) != l.tracks.end()) {
                index = i;
                break;
            }
            if (l.name == soma::groups[soma::group(b)]) index = i;
        }
        if (index >= 0) select(e, index);
    }
    e.state.goal = -1;
    const auto& goals = d.layers[e.state.layer].goals;
    for (int i = 0; i < int(goals.size()); ++i)
        if (goals[i].joint == b) e.state.goal = i;
}
void transport(CharacterStudioShell& s, const soma::Document& d) {
    if (s.preview_paused() && s.preview_time() >= d.duration) s.set_preview_time(0);
    s.set_preview_paused(!s.preview_paused());
}
void key(StudioSoma& e, const BoneLocalTransform& value, unsigned gesture = 0) {
    const auto q = value.rotation;
    Json a = {{"action", "key"}, {"rotation", {q.x, q.y, q.z, q.w}}};
    if (e.joint == 0) a["position"] = xyz(value.translation);
    e.queue(std::move(a), gesture);
}
} // namespace

void StudioSoma::queue(Json command, unsigned group) {
    // Commit once after all panels have released their references.
    pending = std::move(command);
    gesture = group;
}

void StudioSoma::draw(CharacterStudioShell& s, ICharacterStudioTool& host, CharacterToolFrameActions& actions) {
    const auto& d = state.doc;
    const auto& io = ImGui::GetIO();
    const auto* vp = ImGui::GetMainViewport();
    const auto [x, y] = vp->Pos;
    const auto [w, h] = vp->Size;
    const float top = ImGui::GetFrameHeight() + 14;
    const float bottom = std::clamp(.23f * h, 150.f, 218.f);
    const float left = std::min(w * .24f, std::clamp(w * .19f, 225.f, 330.f));
    const float right = std::min(w * .34f, std::clamp(w * .24f, 310.f, 425.f));
    const float mid = h - bottom - top - 4;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) last_gesture = 0;
    if (!io.WantTextInput
        && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) transport(s, d);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) seek(s, d.frame(s.preview_time()) - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) seek(s, d.frame(s.preview_time()) + 1);
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) seek(s, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_End)) seek(s, d.count() - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ask_close = true;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
            queue({{"action", io.KeyShift ? "redo" : "undo"}});
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) queue({{"action", "redo"}});
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) queue({{"action", "save"}});
        if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) {
            if (active_ik(*this)) {
                const auto& l = d.layers[state.layer];
                queue({{"action", "goal"},
                       {"index", state.goal},
                       {"target", xyz(soma::position(l.goals[state.goal], s.preview_time(), l.interpolation))}});
            } else if (tool == 1 && effector(joint))
                queue({{"action", "goal"}});
            else
                queue({{"action", "key"}});
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            queue({{"action", active_ik(*this) ? "delete_target" : "delete_key"}, {"index", state.goal}});
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            s.focus_camera_full_body();
            camera_offset = {};
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1, 1});
    place(x, y, w, top);
    if (ImGui::Begin("##SomaTools", nullptr, flags)) {
        if (ImGui::Button("< Library")) ask_close = true;
        ImGui::SameLine();
        ImGui::TextColored(studio::blue, "SOMA  /  %d", soma::has_detail(d) ? 77 : 30);
        ImGui::SameLine();
        ImGui::BeginDisabled(undo.empty());
        if (ImGui::Button("Undo")) queue({{"action", "undo"}});
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(redo.empty());
        if (ImGui::Button("Redo")) queue({{"action", "redo"}});
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (button("Source", compare)) compare = !compare;
        hint("Compare the original take at the same time.");
        ImGui::SameLine();
        ImGui::Checkbox("Rig", &show_rig);
        ImGui::SameLine();
        ImGui::Checkbox("Path", &path);
        ImGui::SameLine();
        ImGui::Checkbox("Follow", &follow);
        ImGui::SameLine();
        ImGui::Checkbox("Ghost", &ghost);
        ImGui::SameLine();
        ImGui::Checkbox("COM", &show_balance);
        hint("Show the estimated center of mass and floor projection.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(65.f, ImGui::GetContentRegionAvail().x - 165.f));
        ImGui::InputTextWithHint("##take", "Take name", name.data(), name.size());
        ImGui::SameLine();
        if (button(dirty() ? "Save new take *" : "Save new take", true, {-1, 0})) queue({{"action", "save"}});
        hint("Ctrl+S   Save layers and bake a new .naneanim. The source stays unchanged.");
    }
    ImGui::End();
    ImGui::PopStyleVar();
    place(x, y + top + 2, left, mid);
    if (ImGui::Begin("##SomaLayers", nullptr, flags & ~ImGuiWindowFlags_NoScrollbar)) layers(s);
    ImGui::End();
    place(x + left + 2, y + top + 2, w - left - right - 4, mid);
    s.draw_viewport_panel(host, actions);
    place(x + w - right, y + top + 2, right, mid);
    if (ImGui::Begin("##SomaSettings", nullptr, flags & ~ImGuiWindowFlags_NoScrollbar)) inspector(s);
    ImGui::End();
    place(x, y + h - bottom, w, bottom);
    if (ImGui::Begin("##SomaTime", nullptr, flags)) timeline(s);
    ImGui::End();
    if (pending) {
        try {
            change(s, *pending, gesture);
        } catch (const std::exception& e) {
            error = e.what();
        }
        pending.reset();
    }
    if (ask_close) {
        ask_close = false;
        if (dirty())
            ImGui::OpenPopup("Unsaved animation");
        else
            exit = true;
    }
    if (ImGui::BeginPopupModal("Unsaved animation", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Save a new take before returning to the library?");
        if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
        if (button("Save and return", true)) {
            try {
                change(s, {{"action", "save"}});
                exit = true;
                ImGui::CloseCurrentPopup();
            } catch (const std::exception& e) {
                error = e.what();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard edits")) {
            exit = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void StudioSoma::layers(CharacterStudioShell& s) {
    const auto& d = state.doc;
    const int n = state.layer;
    const auto& l = d.layers[n];
    ImGui::TextDisabled("SOURCE");
    ImGui::TextWrapped("%s", label.c_str());
    ImGui::SeparatorText("Layers");
    if (ImGui::Button("+ Add")) queue({{"action", "add"}});
    hint("Add local rotations and hip offsets over the layers above.");
    ImGui::SameLine();
    if (ImGui::Button("+ Override")) queue({{"action", "add"}, {"name", "Pose"}, {"additive", false}});
    ImGui::SameLine();
    if (ImGui::Button("Copy")) queue({{"action", "duplicate"}});
    const float row = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("##stack",
                          {0, std::min(8.2f * row, std::max(4.f * row, ImGui::GetWindowHeight() * .34f))},
                          ImGuiChildFlags_Borders)) {
        for (int i = 0; i < int(d.layers.size()); ++i) {
            const auto& item = d.layers[i];
            ImGui::PushID(i);
            if (button("M", item.mute)) queue({{"action", "layer"}, {"layer", i}, {"mute", !item.mute}});
            hint("Mute");
            ImGui::SameLine(0, 2);
            if (button("S", item.solo)) queue({{"action", "layer"}, {"layer", i}, {"solo", !item.solo}});
            hint("Solo");
            ImGui::SameLine();
            const auto p = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable("##layer", n == i, 0, {width, ImGui::GetFrameHeight()})) {
                select(*this, i);
                if (!item.goals.empty() && item.tracks.empty()) {
                    joint = item.goals.front().joint;
                    state.goal = 0;
                    tool = 1;
                    page = 0;
                } else if (!item.tracks.empty())
                    joint = item.tracks.front().bone_index;
                else
                    for (int b = 0; b < soma::joints; ++b)
                        if (item.name == soma::groups[soma::group(b)]) {
                            joint = b;
                            break;
                        }
            }
            if (i == n && n != last_visible_layer) {
                if (n != 0 || last_visible_layer != -1) ImGui::SetScrollHereY(.45f);
                last_visible_layer = n;
            }
            auto* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, {p.x + 2, p.y + row - 4}, item.additive ? amber : cyan);
            dl->PushClipRect(p, {p.x + width - 30, p.y + row}, true);
            dl->AddText({p.x + 7, p.y + 3}, item.mute ? subdued : white, item.name.c_str());
            dl->PopClipRect();
            char weight[12];
            std::snprintf(weight, sizeof weight, "%.0f", item.weight * 100);
            dl->AddText({p.x + width - 27, p.y + 3}, subdued, weight);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##rename", rename.data(), rename.size(), ImGuiInputTextFlags_EnterReturnsTrue)
        || ImGui::IsItemDeactivatedAfterEdit())
        queue({{"action", "layer"}, {"name", rename.data()}});
    ImGui::BeginDisabled(n == 0);
    if (ImGui::Button("Up")) queue({{"action", "order"}, {"to", n - 1}});
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(n + 1 == int(d.layers.size()));
    if (ImGui::Button("Down")) queue({{"action", "order"}, {"to", n + 1}});
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Remove")) queue({{"action", "remove"}});
    float weight = l.weight;
    ImGui::SetNextItemWidth(-62);
    if (ImGui::SliderFloat("Weight", &weight, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp))
        queue({{"action", "layer"}, {"weight", weight}}, 1);
    float env = soma::envelope(l, s.preview_time());
    ImGui::SetNextItemWidth(-62);
    if (ImGui::SliderFloat("Fade", &env, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp))
        queue({{"action", "layer"}, {"key_weight", env}}, 2);
    hint("Animate this multiplier over the timeline.");
    if (ImGui::Button("Key fade")) queue({{"action", "layer"}, {"key_weight", env}});
    ImGui::SameLine();
    if (ImGui::Button("Clear key")) queue({{"action", "layer"}, {"remove_weight", true}});
    bool additive = l.additive;
    if (ImGui::Checkbox("Additive", &additive)) queue({{"action", "layer"}, {"additive", additive}});
    ImGui::SameLine();
    ImGui::TextDisabled("%zu %s   %zu IK", l.tracks.size(), l.tracks.size() == 1 ? "joint" : "joints",
                        l.goals.size());
    int mode = l.interpolation;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##interpolation", &mode, "Linear / SLERP\0Ease in and out\0Hold pose\0"))
        queue({{"action", "layer"}, {"interpolation", mode}});
    ImGui::SeparatorText("Key reduction");
    ImGui::Text("%zu keys", d.keys());
    ImGui::SetNextItemWidth(-80);
    ImGui::DragFloat("mm", &mm, .05f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(-80);
    ImGui::DragFloat("Degrees", &degrees, .025f, 0, 45, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::Button("Reduce layer")) queue({{"action", "reduce"}});
    ImGui::SameLine();
    if (ImGui::Button("All")) queue({{"action", "reduce"}, {"all", true}});
    ImGui::TextDisabled("Local channel tolerances");
}

void StudioSoma::inspector(CharacterStudioShell& s) {
    const auto& d = state.doc;
    const auto& rig = s.active_skeleton();
    const int frame = d.frame(s.preview_time());
    const float time = d.time(frame);
    const auto& sample = result.samples[frame];
    constexpr const char* tabs[]{"Pose", "Clean", "Warp", "Match", "Time"};
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine(0, 2);
        if (button(tabs[i], page == i)) {
            page = i;
            ImGui::SetScrollY(0);
        }
    }
    ImGui::Separator();
    const auto range = [&] {
        ImGui::SetNextItemWidth(-65);
        if (ImGui::DragInt("First", &range_start, 1, 0, d.count() - 1, "%d", ImGuiSliderFlags_AlwaysClamp))
            range_end = std::max(range_start, range_end);
        ImGui::SetNextItemWidth(-65);
        if (ImGui::DragInt("Last", &range_end, 1, 0, d.count() - 1, "%d", ImGuiSliderFlags_AlwaysClamp))
            range_start = std::min(range_start, range_end);
        if (ImGui::Button("In here")) {
            range_start = frame;
            range_end = std::max(range_end, frame);
        }
        ImGui::SameLine();
        if (ImGui::Button("Out here")) {
            range_end = frame;
            range_start = std::min(range_start, frame);
        }
        ImGui::SameLine();
        if (ImGui::Button("Full")) {
            range_start = 0;
            range_end = d.count() - 1;
        }
    };
    if (page == 0) {
        if (button("FK / Rotate", tool == 0)) tool = 0;
        ImGui::SameLine();
        if (button("IK / Pin", tool == 1)) tool = 1;
        ImGui::SameLine();
        if (button("Hips", joint == 0)) {
            pick(*this, 0);
            tool = 0;
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##Joint", soma::joint_name(joint))) {
            for (int b = 0; b < soma::full_joints; ++b) {
                if (b == soma::joints) ImGui::SeparatorText("SOMA-77");
                if (ImGui::Selectable(soma::joint_name(b), joint == b)) {
                    pick(*this, b);
                    if (b >= soma::joints) tool = 0;
                }
                if (joint == b) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("Layer    %s", d.layers[state.layer].name.c_str());
        if (tool == 0) {
            if (hand_focus >= 0) ImGui::SetNextItemOpen(true, ImGuiCond_Appearing);
            if (ImGui::TreeNode("SOMA-77 hands")) {
                if (button("Left", hand == 0)) hand = 0;
                ImGui::SameLine();
                if (button("Right", hand == 1)) hand = 1;
                ImGui::SameLine();
                if (button(hand_focus == hand ? "Full body" : "Focus", hand_focus == hand))
                    focus_hand(s, hand_focus == hand ? -1 : hand);
                ImGui::SliderFloat("Grip", &curl, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat("Spread", &spread, -1, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if (button("Key grip", true))
                    queue({{"action", "grip"}, {"side", hand}, {"close", curl}, {"spread", spread}});
                ImGui::SameLine();
                if (ImGui::Button("Open hand")) queue({{"action", "grip"}, {"side", hand}, {"close", 0}});
                if (render_index[hand == 0 ? 35 : 57] < 0)
                    ImGui::TextWrapped("This rig has no mapped fingers. SOMA-77 keys are kept for NPZ export.");
                ImGui::TreePop();
            }
            if (joint >= soma::joints && render_index[joint] < 0) {
                const bool combined = joint >= 34 && joint < 74 && render_index[joint + 1] >= 0
                                      && std::string_view(soma::joint_name(joint)).ends_with("1");
                ImGui::TextDisabled(combined ? "Combined at knuckle" : "NPZ only on this rig");
            }
            auto value = soma::joint_value(d.layers[state.layer], rig, joint, time);
            auto angles = glm::degrees(glm::eulerAngles(value.rotation));
            if (vector3("Local rotation   X / Y / Z  (deg)", angles, .25f, "%.1f")) {
                value.rotation = Q(glm::radians(angles));
                key(*this, value, 3);
            }
            if (joint == 0 && vector3("Root translation   X / Y / Z  (m)", value.translation, .002f))
                key(*this, value, 4);
            ImGui::SetNextItemWidth(-105);
            ImGui::SliderInt("Falloff", &radius, 0, 60, "%d frames", ImGuiSliderFlags_AlwaysClamp);
            hint("Spread a correction over nearby frames. Zero edits just this key.");
            if (button("Set key  K", true)) key(*this, value);
            ImGui::SameLine();
            if (ImGui::Button("Delete key")) queue({{"action", "delete_key"}});
            if (ImGui::Button("Copy key")) clipboard = value;
            ImGui::SameLine();
            ImGui::BeginDisabled(!clipboard);
            if (ImGui::Button("Paste key")) key(*this, *clipboard);
            ImGui::EndDisabled();
            if (ImGui::Button("Capture FK pose as layer", {-1, 0})) queue({{"action", "pose"}});
            ImGui::BeginDisabled(d.layers[state.layer].additive);
            if (ImGui::Button("Key pose")) queue({{"action", "pose"}, {"current", true}});
            ImGui::SameLine();
            if (ImGui::Button("Mirror pose")) queue({{"action", "pose"}, {"current", true}, {"mirror", true}});
            ImGui::EndDisabled();
            ImGui::TextWrapped("Drag a joint to rotate it. Drag Hips to translate. A single key holds for the "
                               "whole layer. Key the fade to isolate a correction.");
        } else {
            for (int j = 0; j < 4; ++j) {
                if (j % 2) ImGui::SameLine(0, 2);
                const auto b = soma::ends[j];
                if (button(rig.bones[b].name.c_str(), joint == b, {(ImGui::GetWindowWidth() - 34) * .48f, 0}))
                    pick(*this, b);
            }
            ImGui::SeparatorText("Pin interval");
            range();
            ImGui::BeginDisabled(!effector(joint));
            if (button("Pin here", true))
                queue({{"action", "goal"}, {"first", range_start}, {"last", range_end}, {"hold_rotation", true}});
            ImGui::SameLine();
            if (ImGui::Button("One frame")) queue({{"action", "goal"}});
            if (ImGui::Button("Extract IK path")) queue({{"action", "extract_ik"}});
            ImGui::EndDisabled();
            hint("Trace this effector in the selected interval on a new layer.");
            ImGui::SameLine();
            if (ImGui::Button("All four")) queue({{"action", "extract_ik"}, {"all", true}});
            hint("Unbake positions and orientations of both hands and both feet.");
            ImGui::TextDisabled("Targets on this layer");
            const auto& goals = d.layers[state.layer].goals;
            for (int i = 0; i < int(goals.size()); ++i) {
                const auto& g = goals[i];
                char text[96];
                std::snprintf(text, sizeof text, "%s   %d - %d   /  %zu keys##%d", rig.bones[g.joint].name.c_str(),
                              d.frame(g.begin), d.frame(g.end), g.positions.size() + g.orientations.size(), i);
                if (ImGui::Selectable(text, state.goal == i)) {
                    state.goal = i;
                    joint = g.joint;
                    range_start = d.frame(g.begin);
                    range_end = d.frame(g.end);
                    seek(s, range_start);
                }
            }
            const int i = state.goal;
            if (i >= 0 && i < int(goals.size())) {
                const auto& g = goals[i];
                V target = soma::position(g, time, d.layers[state.layer].interpolation), pole = g.pole;
                if (vector3("Target   X / Y / Z  (m)", target, .002f))
                    queue({{"action", "goal"}, {"index", i}, {"target", xyz(target)}}, 5);
                if (ImGui::Button("Key target")) queue({{"action", "goal"}, {"index", i}, {"target", xyz(target)}});
                ImGui::SameLine();
                if (ImGui::Button("Delete key")) queue({{"action", "delete_target"}, {"index", i}});
                if (ImGui::Button("Use interval"))
                    queue({{"action", "goal"}, {"index", i}, {"first", range_start}, {"last", range_end}});
                ImGui::SameLine();
                if (ImGui::Button("Unpin")) queue({{"action", "delete_goal"}, {"index", i}});
                auto weight = g.weight, blend = g.fade;
                ImGui::SetNextItemWidth(-75);
                if (ImGui::SliderFloat("Weight", &weight, 0, 1))
                    queue({{"action", "goal"}, {"index", i}, {"weight", weight}}, 6);
                ImGui::SetNextItemWidth(-75);
                if (ImGui::SliderFloat("Ease (s)", &blend, 0, std::min(1.f, d.duration)))
                    queue({{"action", "goal"}, {"index", i}, {"fade", blend}}, 7);
                if (vector3("Pole direction   (0 = automatic)", pole, .01f))
                    queue({{"action", "goal"}, {"index", i}, {"pole", xyz(pole)}}, 8);
                auto hold = g.hold_rotation;
                if (ImGui::Checkbox("Control orientation", &hold))
                    queue({{"action", "goal"}, {"index", i}, {"hold_rotation", hold}});
                V angles =
                    glm::degrees(glm::eulerAngles(soma::orientation(g, time, d.layers[state.layer].interpolation)));
                if (hold && vector3("World orientation  (deg)", angles, .25f, "%.1f"))
                    queue({{"action", "goal"}, {"index", i}, {"degrees", xyz(angles)}}, 9);
            } else
                ImGui::TextWrapped(
                    "Drag a hand or foot on the rig to set a target. Use another frame to animate it.");
        }
        float pull = d.cleanup.pull;
        ImGui::SeparatorText("Full body IK");
        ImGui::SetNextItemWidth(-92);
        if (ImGui::SliderFloat("Body pull", &pull, 0, 1)) queue({{"action", "cleanup"}, {"pull", pull}}, 10);
        ImGui::Text("Reach error   %.1f mm", 1000 * sample.target_error);
    } else if (page == 1) {
        const auto& c = d.cleanup;
        auto enabled = c.enabled;
        if (ImGui::Checkbox("Apply cleanup", &enabled)) queue({{"action", "cleanup"}, {"enabled", enabled}});
        const auto option = [&](const char* title, const char* field, float value, float lo = 0, float hi = 1) {
            ImGui::SetNextItemWidth(-113);
            if (ImGui::SliderFloat(title, &value, lo, hi, "%.3f", ImGuiSliderFlags_AlwaysClamp))
                queue({{"action", "cleanup"}, {field, value}}, ImGui::GetItemID());
        };
        ImGui::SeparatorText("Ground and contacts");
        if (!result.recorded.empty()) {
            int mode = c.contact_mode;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::Combo("##contactMode", &mode,
                             "Detect by motion\0Recorded contacts\0Recorded and detected\0"))
                queue({{"action", "cleanup"}, {"contact_mode", mode}});
            hint("Foot rows show recorded heel and toe marks above the effective stance.");
        }
        option("Height (m)", "height", c.height, -1, 1);
        option("Slope X", "slope_x", c.slope_x, -1, 1);
        option("Slope Z", "slope_z", c.slope_z, -1, 1);
        if (ImGui::TreeNode("Steps and ramps")) {
            ImGui::TextWrapped("Add a raised surface under a foot at this frame, then enable Placement.");
            if (ImGui::Button("+ Left foot")) queue({{"action", "platform"}, {"foot", 0}});
            ImGui::SameLine();
            if (ImGui::Button("+ Right foot")) queue({{"action", "platform"}, {"foot", 1}});
            for (int i = 0; i < int(c.platforms.size()); ++i) {
                ImGui::PushID(i);
                auto p = c.platforms[i];
                ImGui::Text("Surface %d", i + 1);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) queue({{"action", "delete_platform"}, {"index", i}});
                bool edited = vector3("Center X / height / Z  (m)", p.center, .002f);
                ImGui::SetNextItemWidth(-85);
                edited |= ImGui::DragFloat2("Size X/Z", &p.size.x, .002f, .02f, 100, "%.3f",
                                            ImGuiSliderFlags_AlwaysClamp);
                ImGui::SetNextItemWidth(-85);
                edited |=
                    ImGui::DragFloat2("Slope X/Z", &p.slope.x, .002f, -2, 2, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                if (edited)
                    queue({{"action", "platform"},
                           {"index", i},
                           {"center", xyz(p.center)},
                           {"width", p.size.x},
                           {"length", p.size.y},
                           {"slope_x", p.slope.x},
                           {"slope_z", p.slope.y}},
                          25 + i);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        option("Gap (m)", "clearance", c.clearance, 0, .2f);
        option("Speed (m/s)", "speed", c.speed, 0, 3);
        if (ImGui::TreeNode("In-place travel (m/s)")) {
            option("Right", "travel_x", c.travel.x, -10, 10);
            option("Forward", "travel_z", c.travel.y, -10, 10);
            ImGui::TreePop();
        }
        ImGui::SeparatorText("Correction");
        option("Foot lock", "lock", c.lock);
        option("Placement", "placement", c.placement);
        option("Smoothing", "smooth", c.smooth);
        option("Balance", "balance", c.balance);
        option("Flight", "flight", c.flight);
        if (button("Plant feet", true))
            queue({{"action", "cleanup"}, {"enabled", true}, {"lock", 1}, {"placement", 1}});
        ImGui::SameLine();
        if (ImGui::Button("Clear fixes"))
            queue({{"action", "cleanup"},
                   {"lock", 0},
                   {"placement", 0},
                   {"smooth", 0},
                   {"balance", 0},
                   {"flight", 0}});
        ImGui::SeparatorText("Peak errors   /   before and after");
        const auto& a = result.before;
        const auto& b = result.after;
        const auto peak = [&](const char* title, float before, float after, const char* unit, int index) {
            char line[112];
            std::snprintf(line, sizeof line, "%s   %.2f -> %.2f %s   /  f%d", title, before, after, unit, index);
            if (ImGui::Selectable(line, frame == index && after > .001f)) seek(s, index);
            hint("Go to the peak after correction");
        };
        peak("Slide", a.slide * 100, b.slide * 100, "cm/s", b.slide_frame);
        peak("Depth", a.penetration * 1000, b.penetration * 1000, "mm", b.penetration_frame);
        peak("Support", a.unsupported * 100, b.unsupported * 100, "cm", b.unsupported_frame);
        peak("Flight", a.gravity_error, b.gravity_error, "m/s2", b.gravity_frame);
        peak("IK", a.target_error * 1000, b.target_error * 1000, "mm", b.target_frame);
        ImGui::TextWrapped("Static support is an estimate. Running, rolling and external supports can exceed it.");
        if (ImGui::CollapsingHeader("Override contact intervals")) {
            range();
            for (int foot = 0; foot < 2; ++foot) {
                ImGui::PushID(foot);
                ImGui::Text("%s foot", foot == 0 ? "Left" : "Right");
                ImGui::SameLine();
                if (ImGui::Button("Plant"))
                    queue({{"action", "contact"},
                           {"first", range_start},
                           {"last", range_end},
                           {"foot", foot},
                           {"planted", true}});
                ImGui::SameLine();
                if (ImGui::Button("Release"))
                    queue({{"action", "contact"},
                           {"first", range_start},
                           {"last", range_end},
                           {"foot", foot},
                           {"planted", false}});
                ImGui::PopID();
            }
            for (int i = 0; i < int(d.contact_edits.size()); ++i) {
                const auto& edit = d.contact_edits[i];
                ImGui::PushID(i);
                if (ImGui::SmallButton("X")) queue({{"action", "delete_contact"}, {"index", i}});
                ImGui::SameLine();
                ImGui::Text("%s   %d - %d   %s", edit.foot == 0 ? "Left" : "Right", edit.first, edit.last,
                            edit.planted ? "Plant" : "Release");
                ImGui::PopID();
            }
        }
        ImGui::SeparatorText("Detected contacts");
        for (int i = 0; i < int(result.contacts.size()); ++i) {
            const auto& c0 = result.contacts[i];
            char text[64];
            std::snprintf(text, sizeof text, "%s   %d - %d##%d", c0.foot ? "Right" : "Left", c0.first, c0.last, i);
            if (ImGui::Selectable(text, frame >= c0.first && frame <= c0.last)) {
                range_start = c0.first;
                range_end = c0.last;
                seek(s, c0.first);
                pick(*this, c0.foot ? 28 : 24);
            }
        }
    } else if (page == 2) {
        ImGui::SeparatorText("Root motion");
        if (ImGui::Button("Edit Hips keys", {-1, 0})) {
            pick(*this, 0);
            page = tool = 0;
        }
        ImGui::Text("Hips  %.3f   %.3f   %.3f m", sample.root.x, sample.root.y, sample.root.z);
        ImGui::SeparatorText("Motion warping");
        range();
        const auto& w = d.warp;
        if (button("Set warp interval", true, {-1, 0}))
            queue({{"action", "warp"},
                   {"first", range_start},
                   {"last", range_end},
                   {"target", xyz(result.samples[range_end].root)}});
        if (w.enabled) {
            ImGui::Text("Active   %d - %d", d.frame(w.begin), d.frame(w.end));
            V target = w.target;
            if (vector3("Land Hips at   X / Y / Z  (m)", target, .003f))
                queue({{"action", "warp"}, {"target", xyz(target)}}, 11);
            float yaw = w.yaw;
            if (ImGui::SliderFloat("Yaw", &yaw, -180, 180, "%.1f deg"))
                queue({{"action", "warp"}, {"yaw", yaw}}, 12);
            if (ImGui::Button("Disable warp")) queue({{"action", "warp"}, {"enabled", false}});
        }
        ImGui::TextWrapped("The target is the hip position at the end of the interval. Later motion continues in "
                           "the new heading. Use a hand pin for precise contact.");
    } else if (page == 3) {
        ImGui::SeparatorText("Motion matching");
        ImGui::TextWrapped("Select the next clip. Search by foot position, velocity and desired trajectory, then "
                           "blend at the playhead.");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##incoming", incoming.empty() ? "Choose a take..." : incoming.c_str())) {
            const auto option = [&](const std::string& title) {
                if (!s.motion_.removed.contains(title) && ImGui::Selectable(title.c_str(), title == incoming))
                    incoming = title;
            };
            for (const auto& clip : s.preview_clips_)
                if (!clip.name.starts_with("Preview / ")) option(clip.name);
            for (const auto& t : s.motion_.takes)
                if (t.job.contains("action") && t.job.at("action") == "file"
                    && (!t.job.contains("settings") || !t.job.at("settings").contains("action")
                        || t.job.at("settings").at("action") != "face_video"))
                    option(t.label);
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::Combo("##region", &mask, "Full body\0Root\0Spine\0Head\0Left arm\0Right arm\0Left leg\0Right leg\0");
        ImGui::DragFloat2("X/Z m/s", &velocity.x, .05f, -15, 15);
        ImGui::DragFloat("Turn rad/s", &turn, .01f, -6, 6);
        ImGui::DragFloat("Fade (s)", &fade, .01f, .01f, 2);
        ImGui::BeginDisabled(incoming.empty());
        if (button("Match and add layer", true, {-1, 0}))
            queue({{"action", "match"}, {"name", incoming}, {"mask", mask - 1}});
        ImGui::EndDisabled();
        ImGui::TextWrapped(
            "Save imported takes first. The matched layer holds its last key after the next clip ends.");
        ImGui::SeparatorText("Fit whole take to range");
        range();
        ImGui::BeginDisabled(incoming.empty());
        if (ImGui::Button("Mix override")) queue({{"action", "mix"}, {"name", incoming}, {"mask", mask - 1}});
        ImGui::SameLine();
        if (ImGui::Button("Mix additive"))
            queue({{"action", "mix"}, {"name", incoming}, {"mask", mask - 1}, {"additive", true}});
        ImGui::EndDisabled();
        ImGui::TextWrapped(
            "Use the chosen region and fade length. Additive uses motion relative to the incoming first pose.");
    } else {
        ImGui::SeparatorText("Retime all layers");
        range();
        const auto min_last = std::min(soma::max_frames - 1, range_start + 1);
        if (new_last <= range_start) new_last = std::max(min_last, range_end);
        ImGui::SetNextItemWidth(-90);
        ImGui::DragInt("New end", &new_last, 1, min_last, soma::max_frames - 1, "%d", ImGuiSliderFlags_AlwaysClamp);
        const int span = range_end - range_start;
        if (span > 0)
            ImGui::Text("%.2fx   /   %d frames total", float(span) / float(new_last - range_start),
                        d.count() + new_last - range_end);
        if (ImGui::Button("Half speed")) new_last = std::min(soma::max_frames - 1, range_start + 2 * span);
        ImGui::SameLine();
        if (ImGui::Button("Double")) new_last = range_start + std::max(1, (span + 1) / 2);
        ImGui::SameLine();
        if (ImGui::Button("Reset")) new_last = range_end;
        ImGui::BeginDisabled(span < 1 || new_last <= range_start || new_last == range_end);
        if (button("Retime selection", true, {-1, 0})) queue({{"action", "retime"}, {"to", new_last}});
        ImGui::EndDisabled();
        ImGui::TextWrapped("Stretch the selected interval. Later keys, pins, contacts and events move together.");
        ImGui::SeparatorText("Loop seam");
        const auto& seam = result.seam;
        ImGui::Text("Joint gap   %.2f deg   %s", seam.angle, soma::joint_name(seam.joint));
        ImGui::Text("Hips   %.1f mm   /   %.2f m/s", 1000 * seam.height, seam.velocity);
        hint("Vertical gap and velocity difference, aligned to the end heading.");
        const int limit = std::max(3, std::min(d.count() - 2, 480));
        loop_frames = std::clamp(loop_frames, 3, limit);
        ImGui::SetNextItemWidth(-110);
        ImGui::DragInt("Tail frames", &loop_frames, 1, 3, limit, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Keep turn", &keep_turn);
        ImGui::BeginDisabled(d.count() < 5);
        if (ImGui::Button("Blend end to start", {-1, 0})) queue({{"action", "close_loop"}});
        ImGui::EndDisabled();
        hint("Adds an FK correction layer. Root travel is preserved. Check the seam after IK and cleanup.");
        ImGui::SeparatorText("Sync events");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##marker", "Event name", event_name.data(), event_name.size());
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##payload", "Payload", payload.data(), payload.size());
        ImGui::SetNextItemWidth(-1);
        ImGui::Combo("##kind", &event_kind, "Generic\0Footstep\0Sound\0Hitbox begin\0Hitbox end\0");
        if (button("Add at playhead", true, {-1, 0}))
            queue({{"action", "event"},
                   {"name", event_name.data()},
                   {"kind", event_kind},
                   {"payload", payload.data()}});
        for (int i = 0; i < int(d.events.size()); ++i) {
            const auto& e = d.events[i];
            ImGui::PushID(i);
            if (ImGui::SmallButton("X")) queue({{"action", "delete_event"}, {"index", i}});
            ImGui::SameLine();
            char line[140];
            std::snprintf(line, sizeof line, "%d    %s", d.frame(e.time_seconds), e.name.c_str());
            if (ImGui::Selectable(line)) seek(s, d.frame(e.time_seconds));
            ImGui::PopID();
        }
    }
}

void StudioSoma::timeline(CharacterStudioShell& s) {
    const auto& d = state.doc;
    const auto& l = d.layers[state.layer];
    int frame = d.frame(s.preview_time());
    if (ImGui::Button("|<")) seek(s, 0);
    ImGui::SameLine();
    if (ImGui::Button("<")) seek(s, frame - 1);
    ImGui::SameLine();
    if (button(s.preview_paused() ? "Play" : "Pause", !s.preview_paused(), {63, 0})) transport(s, d);
    ImGui::SameLine();
    if (ImGui::Button(">")) seek(s, frame + 1);
    ImGui::SameLine();
    if (ImGui::Button(">|")) seek(s, d.count() - 1);
    ImGui::SameLine();
    if (button("Loop", d.loop)) queue({{"action", "loop"}});
    ImGui::SameLine();
    ImGui::SetNextItemWidth(75);
    if (ImGui::DragInt("##frame", &frame, 1, 0, d.count() - 1, "%d", ImGuiSliderFlags_AlwaysClamp)) seek(s, frame);
    ImGui::SameLine();
    ImGui::Text("/ %d    %.2f fps   %.3f s", d.count() - 1, d.rate, s.preview_time());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    ImGui::SliderFloat("##speed", &play_rate, .1f, 2, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
    hint("Playback only");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(86);
    ImGui::SliderFloat("##zoom", &zoom, 1, std::max(1.f, float(d.count()) / 12.f), "Zoom %.1f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (button(graph ? "Dope sheet" : "Curves", graph)) graph = !graph;
    ImGui::SameLine();
    if (!error.empty())
        ImGui::TextColored({1, .48f, .36f, 1}, "%s", error.c_str());
    else if (!message.empty())
        ImGui::TextColored(studio::blue, "%s", message.c_str());
    else
        ImGui::TextDisabled("Arrows   step    /    K   key    /    Ctrl+S   save");
    const auto origin = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    const float height = std::max(98.f, size.y);
    const float left = origin.x + 145.f, right = std::max(origin.x + 165, origin.x + size.x - 12);
    const float width = right - left;
    const float y = origin.y;
    const float lane = (height - 21) / 5.f;
    const float visible = d.duration / zoom;
    if (!ImGui::IsMouseDown(0)
        && (s.preview_time() < timeline_start || s.preview_time() > timeline_start + visible))
        timeline_start = s.preview_time() - .5f * visible;
    timeline_start = std::clamp(timeline_start, 0.f, std::max(0.f, d.duration - visible));
    const auto screen = [&](float t) { return left + width * ((t - timeline_start) / visible); };
    auto& dl = *ImGui::GetWindowDrawList();
    dl.AddRectFilled(origin, {right + 8, y + height}, ink);
    if (graph) {
        curves(s, left, y, width, height, visible);
        return;
    }
    const bool ik = active_ik(*this);
    const char* labels[]{soma::joint_name(joint), "Fade / IK", "Left foot", "Right foot", "Events"};
    for (int i = 0; i < 5; ++i) {
        const float pos = y + 21 + i * lane;
        dl.AddRectFilled({origin.x, pos}, {right + 8, pos + lane - 1},
                         (i % 2) != 0 ? IM_COL32(25, 27, 30, 255) : IM_COL32(21, 23, 26, 255));
        dl.AddText({origin.x + 7, pos + (lane - ImGui::GetFontSize()) * .5f}, i == 0 ? white : subdued, labels[i]);
    }
    dl.AddText({origin.x + 7, y + 1}, subdued, "Frames");
    dl.PushClipRect({left - 6, y}, {right + 8, y + height}, true);
    if (page == 4 || page == 2 || page == 3 || (page == 0 && tool == 1)) {
        const float a = screen(d.time(range_start)), b = screen(d.time(range_end));
        dl.AddRectFilled({a, y + 14}, {b, y + height}, IM_COL32(61, 159, 204, 24));
        dl.AddLine({a, y + 14}, {b, y + 14}, cyan, 2);
    }
    if (radius > 0 && tool == 0)
        dl.AddRectFilled({screen(d.time(frame - radius)), y + 21}, {screen(d.time(frame + radius)), y + 21 + lane},
                         IM_COL32(230, 148, 65, 52));
    int stride = 1;
    while (width * float(stride) / (float(d.count() - 1) / zoom) < 44.f)
        stride *= 2;
    char tick[20];
    for (int i = 0; i < d.count(); i += stride) {
        const float x = screen(d.time(i));
        if (x < left - 1 || x > right) continue;
        std::snprintf(tick, sizeof tick, "%d", i);
        dl.AddText({std::min(x + 2, right + 4 - ImGui::CalcTextSize(tick).x), y}, subdued, tick);
        dl.AddLine({x, y + 14}, {x, y + height}, IM_COL32(80, 86, 91, 100));
    }
    const auto mid = [&](int i) { return y + 21 + (float(i) + .5f) * lane; };
    const float half = std::min(6.f, lane * .32f);
    const auto diamond = [&](float t, int line, ImU32 color) {
        const auto x = screen(t), m = mid(line);
        if (x >= left - 1 && x <= right + 1)
            dl.AddQuadFilled({x - half, m}, {x, m - half}, {x + half, m}, {x, m + half}, color);
    };
    const auto& io = ImGui::GetIO();
    const auto track = std::ranges::find(l.tracks, joint, &BoneAnimationTrack::bone_index);
    float nearest = 9.f, candidate = -1;
    Drag candidate_drag = Drag::none;
    int candidate_index = -1;
    const auto hit = [&](float t, int row, Drag kind, int index = -1) {
        if (std::abs(io.MousePos.y - mid(row)) > lane * .5f) return;
        const auto dist = std::abs(screen(t) - io.MousePos.x);
        if (dist >= nearest) return;
        nearest = dist;
        candidate = t;
        candidate_drag = kind;
        candidate_index = index;
    };
    const auto draw = [&](const auto& keys, ImU32 color) {
        for (const auto& k : keys) {
            hit(k.time, 0, ik ? Drag::goal_key : Drag::joint_key, state.goal);
            diamond(k.time, 0, frame == d.frame(k.time) ? white : color);
        }
    };
    if (ik) {
        draw(l.goals[state.goal].positions, mint);
        draw(l.goals[state.goal].orientations, cyan);
    } else if (track != l.tracks.end()) {
        draw(track->translations, amber);
        draw(track->rotations, amber);
    }
    for (const auto& k : l.envelope) {
        hit(k.time, 1, Drag::fade_key);
        diamond(k.time, 1, cyan);
    }
    for (const auto& g : l.goals) {
        dl.AddLine({screen(g.begin), mid(1)}, {screen(g.end), mid(1)}, mint, 3);
        if (!ik)
            for (const auto& k : g.positions)
                diamond(k.time, 1, mint);
    }
    for (const auto& [bit, first, last] : result.markers) {
        const float y0 = mid(2 + bit / 2) - half - 2.f - (bit % 2) * 2.f;
        dl.AddLine({screen(d.time(first)), y0}, {screen(d.time(last)) + 1, y0}, bit % 2 == 0 ? amber : subdued,
                   1.4f);
    }
    for (const auto& c : result.contacts) {
        const auto m = mid(2 + c.foot);
        dl.AddRectFilled({screen(d.time(c.first)), m - half}, {screen(d.time(c.last)), m + half},
                         c.foot ? mint : cyan, 2);
    }
    for (const auto& c : d.contact_edits) {
        const float m = mid(2 + c.foot) + half + 1;
        dl.AddLine({screen(d.time(c.first)), m}, {screen(d.time(c.last)) + 1, m}, c.planted ? amber : red, 2);
    }
    for (int i = 0; i < int(d.events.size()); ++i) {
        const auto& e = d.events[i];
        hit(e.time_seconds, 4, Drag::event, i);
        diamond(e.time_seconds, 4, amber);
        dl.AddText({screen(e.time_seconds) + 7, mid(4) - ImGui::GetFontSize() * .5f}, white, e.name.c_str());
    }
    const float cursor = screen(s.preview_time());
    dl.AddLine({cursor, y + 9}, {cursor, y + height}, red, 1.7f);
    dl.AddTriangleFilled({cursor - 5, y + 3}, {cursor + 5, y + 3}, {cursor, y + 11}, red);
    dl.PopClipRect();
    ImGui::SetCursorScreenPos({left - 6, y});
    ImGui::InvisibleButton("##soma-time", {width + 12, height});
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (io.MouseWheel != 0) {
            const float u = std::clamp((io.MousePos.x - left) / width, 0.f, 1.f);
            zoom = std::clamp(zoom * std::pow(1.2f, io.MouseWheel), 1.f, std::max(1.f, float(d.count()) / 12));
            timeline_start += u * (visible - d.duration / zoom);
        }
    }
    if (ImGui::IsItemActivated()) {
        key_drag = candidate_drag;
        drag_index = candidate_index;
        key_time = candidate;
    }
    if (ImGui::IsItemActive()) {
        const auto t = timeline_start + visible * std::clamp((io.MousePos.x - left) / width, 0.f, 1.f);
        seek(s, d.frame(key_drag != Drag::none && !ImGui::IsMouseDragging(0) ? key_time : t));
    }
    if (ImGui::IsItemDeactivated() && key_drag != Drag::none) {
        const auto action = key_drag == Drag::goal_key   ? "move_target"
                            : key_drag == Drag::fade_key ? "move_fade"
                            : key_drag == Drag::event    ? "move_event"
                                                         : "move_key";
        key_drag = Drag::none;
        const int from = d.frame(key_time), to = d.frame(s.preview_time());
        if (from != to) queue({{"action", action}, {"frame", from}, {"to", to}, {"index", drag_index}});
    }
}

void StudioSoma::curves(CharacterStudioShell& s, float left, float top, float width, float height, float visible) {
    const auto& d = state.doc;
    const auto& l = d.layers[state.layer];
    const auto& rig = s.active_skeleton();
    const auto& mouse = ImGui::GetIO().MousePos;
    const int current = d.frame(s.preview_time());
    const bool ik = active_ik(*this);
    if (!ik && joint != 0 && curve >= 4) curve = 0;
    ImGui::TextUnformatted(soma::joint_name(joint));
    ImGui::SetNextItemWidth(127);
    constexpr const char* choices[]{"Rotate X", "Rotate Y", "Rotate Z", "Layer fade", "Hips X", "Hips Y", "Hips Z"};
    constexpr const char* targets[]{"IK Rotate X", "IK Rotate Y", "IK Rotate Z", "Layer fade",
                                    "Target X",    "Target Y",    "Target Z"};
    ImGui::Combo("##channel", &curve, ik ? targets : choices, ik || joint == 0 ? 7 : 4);
    const auto read = [&](float time) {
        if (curve == 3) return soma::envelope(l, time);
        if (ik) {
            const auto& goal = l.goals[state.goal];
            return curve < 3 ? glm::degrees(glm::eulerAngles(soma::orientation(goal, time, l.interpolation)))[curve]
                             : soma::position(goal, time, l.interpolation)[curve - 4];
        }
        const auto v = soma::joint_value(l, rig, joint, time);
        return curve < 3 ? glm::degrees(glm::eulerAngles(v.rotation))[curve] : v.translation[curve - 4];
    };
    const auto start = timeline_start;
    const int intervals = std::clamp(int(width * .55f), 8, 1024);
    const auto screen = [&](float t) { return left + (t - start) * width / visible; };
    std::array<float, 1025> values;
    float low = read(start), high = low;
    for (int i = 0; i <= intervals; ++i) {
        values[i] = read(start + visible * (float(i) / float(intervals)));
        low = std::min(low, values[i]);
        high = std::max(high, values[i]);
    }
    if (curve_frame < 0) {
        const float pad = std::max((high - low) * .22f, curve < 3 ? 10.f : .08f);
        curve_min = curve == 3 ? -.05f : low - pad;
        curve_max = curve == 3 ? 1.05f : high + pad;
    }
    const float range = curve_max - curve_min;
    const float base = top + 19, span = height - 24;
    const auto vertical = [&](float v) { return base + span * (curve_max - v) / range; };
    ImGui::Text("%.3f %s", read(d.time(current)), curve < 3 ? "deg" : curve > 3 ? "m" : "");
    ImGui::TextDisabled("Drag to key");
    auto& dl = *ImGui::GetWindowDrawList();
    dl.PushClipRect({left - 6, top}, {left + width + 6, top + height}, true);
    for (int i = 0; i <= 8; ++i) {
        const auto t = start + float(i) * visible / 8;
        const float x = screen(t);
        char text[16];
        std::snprintf(text, sizeof text, "%d", d.frame(t));
        dl.AddLine({x, base}, {x, base + span}, IM_COL32(79, 87, 96, 125));
        dl.AddText({std::min(x, left + width + 4 - ImGui::CalcTextSize(text).x), top}, subdued, text);
    }
    if (curve_min < 0 && curve_max > 0) dl.AddLine({left, vertical(0)}, {left + width, vertical(0)}, subdued);
    const ImU32 color = curve == 3                 ? amber
                        : curve == 0 || curve == 4 ? red
                        : curve == 1 || curve == 5 ? mint
                                                   : cyan;
    for (int i = 1; i <= intervals; ++i) {
        const float step = width / float(intervals);
        dl.AddLine({left + step * float(i - 1), vertical(values[i - 1])},
                   {left + step * float(i), vertical(values[i])}, color, 2);
    }
    const auto points = [&](const auto& keys) {
        for (const auto& k : keys)
            if (k.time >= start && k.time <= start + visible)
                point(dl, {screen(k.time), vertical(read(k.time))}, d.frame(k.time) == current ? white : color,
                      3.5f);
    };
    const auto track = std::ranges::find(l.tracks, joint, &BoneAnimationTrack::bone_index);
    if (curve == 3)
        points(l.envelope);
    else if (ik) {
        if (curve < 3)
            points(l.goals[state.goal].orientations);
        else
            points(l.goals[state.goal].positions);
    } else if (track != l.tracks.end()) {
        if (curve < 3)
            points(track->rotations);
        else
            points(track->translations);
    }
    const auto x = screen(s.preview_time());
    dl.AddLine({x, top + 13}, {x, base + span}, white);
    dl.PopClipRect();
    ImGui::SetCursorScreenPos({left - 6, top});
    ImGui::InvisibleButton("##curve-editor", {width + 12, height});
    const int f = d.frame(start + visible * std::clamp((mouse.x - left) / width, 0.f, 1.f));
    if (ImGui::IsItemActivated()) {
        curve_frame = mouse.y < base ? -1 : f;
        seek(s, f);
    }
    if (ImGui::IsItemActive()) {
        if (curve_frame < 0)
            seek(s, f);
        else if (ImGui::IsMouseDragging(0, 2.f)) {
            const float value = curve_max - range * (mouse.y - base) / span;
            if (curve == 3)
                queue({{"action", "layer"}, {"key_weight", std::clamp(value, 0.f, 1.f)}, {"frame", curve_frame}},
                      19);
            else if (ik) {
                const auto& g = l.goals[state.goal];
                const auto time = d.time(curve_frame);
                auto v = curve < 3 ? glm::degrees(glm::eulerAngles(soma::orientation(g, time, l.interpolation)))
                                   : soma::position(g, time, l.interpolation);
                v[curve < 3 ? curve : curve - 4] = value;
                queue({{"action", "goal"},
                       {"index", state.goal},
                       {"frame", curve_frame},
                       {curve < 3 ? "degrees" : "target", xyz(v)}},
                      19);
            } else {
                auto local = soma::joint_value(l, rig, joint, d.time(curve_frame));
                if (curve < 3) {
                    V angles = glm::eulerAngles(local.rotation);
                    angles[curve] = glm::radians(value);
                    local.rotation = Q(angles);
                } else
                    local.translation[curve - 4] = value;
                key(*this, local, 19);
            }
        }
    }
    if (!ImGui::IsMouseDown(0)) curve_frame = -1;
}

void StudioSoma::overlay(CharacterStudioShell& s, ImVec2 min, ImVec2 max, bool hovered) {
    const auto& p = s.preview_pose_;
    if (p.bone_count < soma::joints) return;
    auto& dl = *ImGui::GetWindowDrawList();
    const auto& rig = s.active_skeleton();
    const auto& camera = s.camera_;
    const auto& d = state.doc;
    const auto& io = ImGui::GetIO();
    const float focal = (max.y - min.y) * .5f / std::tan(glm::radians(s.renderer_.vertical_fov_degrees()) * .5f);
    const auto project = [&](V v) -> std::optional<ImVec2> {
        const V rel = v - camera.position();
        const float z = glm::dot(rel, camera.forward());
        if (z <= .04f) return {};
        return ImVec2{(min.x + max.x) * .5f + glm::dot(rel, camera.right()) * focal / z,
                      (min.y + max.y) * .5f - glm::dot(rel, camera.up()) * focal / z};
    };
    const auto line = [&](V a, V b, ImU32 col, float width = 1.f) {
        auto pa = project(a), pb = project(b);
        if (pa && pb) dl.AddLine(*pa, *pb, col, width);
    };
    const auto at = [&](int b) { return V(p.model_space[b][3]); };
    const auto frame = d.frame(s.preview_time());
    const auto& sample = result.samples[frame];
    dl.PushClipRect(min, max, true);
    if (path) {
        const int step = std::max(1, d.count() / 500);
        for (int i = step; i < d.count(); i += step)
            line(result.samples[i - step].root, result.samples[i].root, IM_COL32(253, 175, 62, 160), 1.8f);
        if (d.warp.enabled)
            if (auto pos = project(d.warp.target)) dl.AddCircle(*pos, 9, amber, 20, 2);
    }
    if (ghost) {
        auto& original = s.motion_scratch_;
        sample_animation_clip(rig, source, s.preview_time(), false, original);
        compute_model_space_pose(rig, original);
        for (int i = 1; i < soma::joints; ++i)
            line(V(original.model_space[i][3]), V(original.model_space[rig.bones[i].parent_index][3]),
                 IM_COL32(178, 196, 221, 135), 2);
    }
    if (show_balance || page == 1) {
        const auto& c = d.cleanup;
        const V drift = V(c.travel.x, 0, c.travel.y) * d.time(frame);
        const V center = sample.center - drift;
        const auto base = [&](V v) {
            return V(v.x, c.height + c.slope_x * (v.x + drift.x) + c.slope_z * (v.z + drift.z), v.z);
        };
        const auto floor = [&](V v) { return V(v.x, soma::ground(c, v + drift).height, v.z); };
        for (int i = -5; i <= 5; ++i) {
            const float u = .2f * i;
            const auto root = sample.root;
            line(base(root + V(u, 0, -1)), base(root + V(u, 0, 1)), IM_COL32(99, 212, 181, 95));
            line(base(root + V(-1, 0, u)), base(root + V(1, 0, u)), IM_COL32(99, 212, 181, 95));
        }
        for (const auto& surface : c.platforms) {
            const auto corner = [&](float x, float z) {
                auto v = surface.center + .5f * V(surface.size.x * x, 0, surface.size.y * z);
                v.y = surface.height(v);
                return v - drift;
            };
            const std::array corners{corner(-1, -1), corner(-1, 1), corner(1, 1), corner(1, -1)};
            for (int i = 0; i < 4; ++i) {
                line(corners[i], corners[(i + 1) % 4], cyan, 1.8f);
                line(corners[i], base(corners[i]), IM_COL32(77, 194, 241, 140));
            }
            for (float u : {-.5f, 0.f, .5f}) {
                line(corner(u, -1), corner(u, 1), IM_COL32(77, 194, 241, 90));
                line(corner(-1, u), corner(1, u), IM_COL32(77, 194, 241, 90));
            }
        }
        line(center, floor(center), amber, 1.5f);
        if (auto pos = project(center)) point(dl, *pos, amber, 5);
        if (auto pos = project(floor(center))) point(dl, *pos, sample.unsupported > .01f ? red : mint, 4);
        for (const auto& c0 : result.contacts)
            if (frame >= c0.first && frame <= c0.last)
                if (auto pos = project(floor(c0.anchor - drift))) dl.AddCircle(*pos, 8, mint, 20, 2);
    }
    int nearest = -1, pin_layer = -1, pin_index = -1;
    float dist = 14;
    if (show_rig) {
        const auto visible = [&](int b) {
            if (hand_focus < 0 && joint < soma::joints) return true;
            if (b == 14 || b == 15) return render_index[35] < 0;
            if (b == 20 || b == 21) return render_index[57] < 0;
            return true;
        };
        for (int b = 1; b < soma::joints; ++b) {
            if (!visible(b)) continue;
            line(at(b), at(rig.bones[b].parent_index), ink, 3);
            line(at(b), at(rig.bones[b].parent_index), b == joint ? amber : IM_COL32(165, 190, 203, 205), 1.4f);
        }
        for (int b = 0; b < soma::joints; ++b)
            if (visible(b))
                if (auto pos = project(at(b))) {
                    const bool handle = effector(b) || b == 0;
                    const float delta = std::hypot(io.MousePos.x - pos->x, io.MousePos.y - pos->y);
                    if (delta < dist && (tool == 0 || handle)) {
                        dist = delta;
                        nearest = b;
                    }
                    point(dl, *pos,
                          b == joint ? amber
                          : handle   ? mint
                                     : cyan,
                          b == joint ? 6.f
                          : handle   ? 4.5f
                                     : 2.5f);
                }
        if (hand_focus >= 0 || joint >= soma::joints) {
            for (int b = soma::joints; b < soma::full_joints; ++b) {
                const int id = render_index[b];
                if (id < 0 || id >= int(p.bone_count) || rig.bones[id].parent_index < 0) continue;
                if (auto pos = project(at(id))) {
                    const auto delta = std::hypot(io.MousePos.x - pos->x, io.MousePos.y - pos->y);
                    if (delta < dist && tool == 0) {
                        dist = delta;
                        nearest = b;
                    }
                    line(at(rig.bones[id].parent_index), at(id), joint == b ? amber : cyan, 1.5f);
                    point(dl, *pos, joint == b ? amber : mint, joint == b ? 5.f : 3.f);
                }
            }
        }
        if (path && active_ik(*this)) {
            const auto& keys = d.layers[state.layer].goals[state.goal].positions;
            const auto step = std::max(std::size_t{1}, keys.size() / 400);
            for (std::size_t i = step; i < keys.size(); i += step)
                line(keys[i - step].value, keys[i].value, IM_COL32(91, 225, 198, 175), 1.8f);
        }
        // The handle remains selectable when the requested position is
        // unreachable and the hand itself is far from the target.
        const bool solo = std::ranges::any_of(d.layers, &soma::Layer::solo);
        float handle_distance = 10.f;
        for (int li = 0; li < int(d.layers.size()); ++li) {
            const auto& l = d.layers[li];
            if (l.mute || (solo && !l.solo)) continue;
            for (int gi = 0; gi < int(l.goals.size()); ++gi) {
                const auto& g = l.goals[gi];
                const auto t = s.preview_time();
                if (t < g.begin - g.fade || t > g.end + g.fade) continue;
                const V v = soma::position(g, t, l.interpolation);
                line(at(g.joint), v, red, 2);
                if (auto pos = project(v)) {
                    const bool selected = state.layer == li && state.goal == gi && tool == 1;
                    dl.AddRect({pos->x - 6, pos->y - 6}, {pos->x + 6, pos->y + 6}, selected ? amber : mint, 0.f,
                               2.f);
                    const auto delta = std::hypot(io.MousePos.x - pos->x, io.MousePos.y - pos->y);
                    if (!io.KeyAlt && delta <= handle_distance) {
                        handle_distance = delta;
                        nearest = g.joint;
                        pin_layer = li;
                        pin_index = gi;
                    }
                }
            }
        }
    }
    if (hovered && nearest >= 0 && !dragging) {
        ImGui::SetTooltip("%s%s", soma::joint_name(nearest), pin_index >= 0 ? "  /  IK target" : "");
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0) && !compare) {
            seek(s, frame);
            if (pin_index >= 0) {
                select(*this, pin_layer);
                state.goal = pin_index;
                joint = nearest;
                const auto& g = d.layers[pin_layer].goals[pin_index];
                range_start = d.frame(g.begin);
                range_end = d.frame(g.end);
            } else
                pick(*this, nearest);
            page = 0;
            if (effector(joint)) tool = io.KeyAlt ? 0 : 1;
            if (joint == 0) tool = 0;
            mouse_start = io.MousePos;
            drag_start = at(render_index[joint]);
            if (pin_index >= 0)
                drag_start = soma::position(d.layers[pin_layer].goals[pin_index], d.time(frame),
                                            d.layers[pin_layer].interpolation);
            const auto local = soma::joint_value(d.layers[state.layer], rig, joint, d.time(frame));
            drag_position = local.translation;
            drag_rotation = local.rotation;
            dragging = true;
        }
    }
    if (!ImGui::IsMouseDown(0)) dragging = false;
    if (dragging && ImGui::IsMouseDragging(0, 2.f)) {
        const float dx = io.MousePos.x - mouse_start.x, dy = io.MousePos.y - mouse_start.y;
        const float scale = glm::dot(drag_start - camera.position(), camera.forward()) / focal;
        const V offset = scale * (camera.right() * dx - (io.KeyShift ? camera.forward() : camera.up()) * dy);
        if (tool == 1 && effector(joint)) {
            Json action = {{"action", "goal"}, {"index", state.goal}, {"target", xyz(drag_start + offset)}};
            if (state.goal < 0) {
                action["first"] = std::min(frame, range_start);
                action["last"] = std::max(frame, range_end);
                action["hold_rotation"] = true;
            }
            queue(std::move(action), 18);
        } else if (joint == 0)
            queue({{"action", "key"}, {"position", xyz(drag_position + offset)}}, 18);
        else if (render_index[joint] >= 0) {
            auto value = soma::joint_value(d.layers[state.layer], rig, joint, d.time(frame));
            const Q parent =
                glm::normalize(glm::quat_cast(p.model_space[rig.bones[render_index[joint]].parent_index]));
            const auto axis = glm::conjugate(parent) * camera.forward();
            if (joint >= soma::joints)
                value.rotation = Q(glm::radians(V(0, dx, dy) * (joint < 53 ? -0.6f : .6f))) * drag_rotation;
            else
                value.rotation = glm::angleAxis((dx - dy) * .01f, axis) * drag_rotation;
            key(*this, value, 18);
        }
    }
    if (compare) dl.AddText({min.x + 12, min.y + 44}, amber, "SOURCE   /   compare");
    const auto pos = ImVec2(min.x + 10, max.y - 31);
    char caption[180];
    std::snprintf(caption, sizeof caption, "%s    /    %s    /    %d", soma::joint_name(joint),
                  tool == 1    ? "IK target"
                  : joint == 0 ? "Move Hips"
                               : "FK rotate",
                  frame);
    dl.AddRectFilled({pos.x - 4, pos.y - 4},
                     {pos.x + ImGui::CalcTextSize(caption).x + 5, pos.y + ImGui::GetFontSize() + 4}, ink);
    dl.AddText(pos, white, caption);
    dl.PopClipRect();
}
} // namespace nane
