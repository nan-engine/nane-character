#include "character_studio_shell.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace nane {
void CharacterStudioShell::sync_views() {
    // The portrait key would otherwise be right beside the face in the front pane.
    const std::array<glm::vec3,3> quad{{{.25f,2.1f,3.f},{-.8f,-.4f,2.f},{0.f,2.2f,-2.6f}}};
    const std::array<glm::vec3,3> single{{{1.35f,2.80f,1.55f},{-1.65f,1.88f,2.20f},{-1.10f,2.70f,-.90f}}};
    for (std::size_t i=0;i<studio_lights_.size();++i)
        if (auto node=preview_scene_.node(studio_lights_[i]))
            node->get().transform.translation=four_views_ ? quad[i] : single[i];
    for (auto id : more_views_) {
        if (auto node = preview_scene_.node(id)) {
            node->get().visible = four_views_;
            node->get().asset_path = preview_model_rel_;
        }
    }
    set_grid_visible(show_grid_);
}

void CharacterStudioShell::set_four_views(bool enabled) {
    if (enabled == four_views_) return;
    four_views_ = enabled;
    if (!enabled) {
        static_cast<void>(renderer_.set_runtime_transform(preview_node_id_,TransformRows{}));
        update_orbit_camera();
    }
    else {
        left_mouse_dragging_tool_ = false;
        focus_camera_full_body();
    }
    sync_views();
    renderer_.notify_camera_cut();
}

void CharacterStudioShell::render_four_views() {
    // Four off-axis projections in one target. The x/z and y/z terms shift
    // each projection by half its viewport even for joints at different depths.
    const auto size = renderer_.editor_viewport_extent();
    const auto f = std::tan(glm::radians(renderer_.vertical_fov_degrees()) * .5f);
    const auto aspect = float(size.width)/std::max(1.f,float(size.height));
    const auto h = imported_ ? imported_->extent.y : package_.body.height_meters;
    const auto w = imported_ ? imported_->extent.x : h;
    auto target = imported_ ? imported_->center : glm::vec3(0,.5f*h,0);
    if (soma_ && soma_->follow && preview_pose_.bone_count) {
        target.x=preview_pose_.model_space[0][3].x;
        target.z=preview_pose_.model_space[0][3].z;
    }
    const float distance = std::max(h, std::min(1.1f*h,w) / std::max(.25f,aspect)) * 1.24f / f;
    const glm::vec3 eye{0,target.y,distance};
    camera_ = FlyCamera(eye, -1.5707963268f, 0);
    const std::array<float,4> yaw{orbit_azimuth_,0.f,1.5707963268f,3.14159265f};
    for (std::size_t i=0;i<4;++i) {
        const auto id = i ? more_views_[i-1] : preview_node_id_;
        const float x = (i%2 ? .5f : -.5f)*f*aspect;
        const float y = (i<2 ? .5f : -.5f)*f;
        auto m = glm::translate(glm::mat4(1),glm::vec3(x*distance,target.y+y*distance,0));
        m[2][0] = -x;
        m[2][1] = -y;
        if (i==0) m = glm::rotate(m,orbit_elevation_,glm::vec3(1,0,0));
        m = glm::rotate(m,-yaw[i],glm::vec3(0,1,0));
        const auto t = glm::transpose(glm::translate(m,-target));
        static_cast<void>(renderer_.set_runtime_transform(id,{t[0],t[1],t[2]}));
        if (i && preview_pose_.bone_count)
            renderer_.set_skinned_model_pose(id,preview_model_rel_,preview_pose_.active_skin_matrices());
    }
}

void CharacterStudioShell::draw_four_views(ImVec2 min, ImVec2 max) {
    auto* d = ImGui::GetWindowDrawList();
    const float w=(max.x-min.x)*.5f,h=(max.y-min.y)*.5f;
    const auto line = IM_COL32(25,25,25,255);
    d->AddLine({min.x+w,min.y},{min.x+w,max.y},line,2);
    d->AddLine({min.x,min.y+h},{max.x,min.y+h},line,2);
    const char* labels[]{"Orbit","Front","Side","Back"};
    const auto& io = ImGui::GetIO();
    const bool over = ImGui::IsItemHovered();
    const int pane = (io.MousePos.x < min.x+w ? 0 : 1)+(io.MousePos.y < min.y+h ? 0 : 2);
    if (over && pane==0 && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
        orbit_azimuth_ -= io.MouseDelta.x*.008f;
        orbit_elevation_ = std::clamp(orbit_elevation_+io.MouseDelta.y*.008f,-1.25f,1.35f);
    }
    for (int i=0;i<4;++i) {
        const ImVec2 p{min.x+float(i%2)*w+9,min.y+float(i/2)*h+8};
        d->AddText(p,IM_COL32(225,225,225,255),labels[i]);
    }
    ImGui::SetCursorScreenPos({max.x-95,min.y+6});
    if (ImGui::SmallButton("Single view") || (over && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
        set_four_views(false);
        if (over && pane>0) {
            orbit_azimuth_ = float(pane-1)*1.5707963268f;
            orbit_elevation_ = 0.f;
        }
        update_orbit_camera();
    }
}
} // namespace nane
