#pragma once

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace nane::studio {
inline constexpr ImVec4 canvas{.016f,.016f,.016f,1};
inline constexpr ImVec4 panel{.037f,.037f,.037f,1};
inline constexpr ImVec4 strip{.026f,.026f,.026f,1};
inline constexpr ImVec4 bar{.044f,.044f,.044f,1};
inline constexpr ImVec4 accent{.055f,.114f,.164f,1};
inline constexpr ImVec4 blue{.34f,.62f,.82f,1};
inline constexpr ImVec4 muted{.415f,.44f,.47f,1};
inline constexpr ImVec4 edge{.012f,.012f,.012f,1};

inline void apply_theme() {
    auto& s = ImGui::GetStyle();
    s.WindowPadding = {9,6};
    s.FramePadding = {6,3};
    s.CellPadding = {6,3};
    s.ItemSpacing = {6,4};
    s.WindowRounding = s.TabRounding = s.FrameRounding = s.PopupRounding = s.ChildRounding = 0;
    s.GrabRounding = s.ScrollbarRounding = 1;
    s.FrameBorderSize = s.PopupBorderSize = 1;
    s.TabBorderSize = s.WindowBorderSize = 0;
    s.ScrollbarSize = 12;
    s.DockingSeparatorSize = 2;
    auto* c = s.Colors;
    c[ImGuiCol_Text] = {.75f,.77f,.8f,1};
    c[ImGuiCol_TextDisabled] = muted;
    c[ImGuiCol_WindowBg] = c[ImGuiCol_ChildBg] = panel;
    c[ImGuiCol_PopupBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_MenuBarBg] = bar;
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = c[ImGuiCol_DockingEmptyBg] = edge;
    c[ImGuiCol_BorderShadow] = {0,0,0,0};
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TableHeaderBg] = c[ImGuiCol_ScrollbarBg] = strip;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = strip;
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = {.062f,.062f,.062f,1};
    c[ImGuiCol_TabDimmedSelectedOverline] = accent;
    c[ImGuiCol_DockingPreview] = {.09f,.22f,.32f,.67f};
    c[ImGuiCol_FrameBg] = c[ImGuiCol_TableRowBg] = canvas;
    c[ImGuiCol_FrameBgHovered] = {.06f,.068f,.075f,1};
    c[ImGuiCol_FrameBgActive] = {.04f,.054f,.062f,1};
    c[ImGuiCol_Button] = {.069f,.069f,.069f,1};
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] =
        {.092f,.117f,.135f,1};
    c[ImGuiCol_Header] = c[ImGuiCol_ButtonActive] = c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_TextSelectedBg] = c[ImGuiCol_HeaderActive] = {.08f,.17f,.24f,1};
    c[ImGuiCol_CheckMark] = c[ImGuiCol_NavCursor] = c[ImGuiCol_TabSelectedOverline] =
        c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_SeparatorHovered] = blue;
    c[ImGuiCol_ScrollbarGrab] = {.12f,.12f,.12f,1};
    c[ImGuiCol_ScrollbarGrabActive] = c[ImGuiCol_ScrollbarGrabHovered] = {.19f,.19f,.19f,1};
}

inline void property(const char* label) {
    const float x = ImGui::GetCursorPosX() + std::clamp(ImGui::GetContentRegionAvail().x * .29f,115.f,156.f);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), x - ImGui::CalcTextSize(label).x - 10));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(x);
    ImGui::SetNextItemWidth(-1.f);
}

inline bool action(const char* label, bool enabled = true, bool primary = true) {
    ImGui::BeginDisabled(!enabled);
    if (primary) ImGui::PushStyleColor(ImGuiCol_Button, accent);
    const bool clicked = ImGui::Button(label, {-1, 26});
    if (primary) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    return clicked;
}

inline bool section(const char* name, bool open = true) {
    ImGui::PushStyleColor(ImGuiCol_Header, strip);
    const bool show = ImGui::CollapsingHeader(name, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    ImGui::PopStyleColor();
    return show;
}

// Keep text entry and the full-height hit area of a native slider. The thin
// track is visual only; ImGui handles keyboard navigation and capture.
struct ParameterEdit { bool changed, finished; };
inline ParameterEdit parameter(const char* name, float* value, float lo, float hi, const char* format = "%.2f") {
    ImGui::PushID(name);
    property(name);
    ImGui::SetNextItemWidth(68.f);
    constexpr auto flags = ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat;
    const bool typed = ImGui::DragFloat("##number", value, (hi - lo) / 500.f, lo, hi, format, flags);
    const bool committed = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine(0,5);
    ImGui::SetNextItemWidth(-1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize,6.f);
    for (auto color : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive,
                       ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive})
        ImGui::PushStyleColor(color, ImVec4{0,0,0,0});
    const bool moved = ImGui::SliderFloat("##track", value, lo, hi, "", flags | ImGuiSliderFlags_NoInput);
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(2);
    const bool released = ImGui::IsItemDeactivatedAfterEdit();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (b.x - a.x > 12.f && ImGui::IsItemVisible()) {
        auto& d = *ImGui::GetWindowDrawList();
        const float y = std::floor((a.y + b.y) * .5f);
        const float t = std::clamp((*value - lo) / (hi - lo), 0.f, 1.f);
        const float x = std::floor(a.x + 5 + (b.x - a.x - 10) * t);
        d.AddRectFilled({a.x,y-2},{b.x,y+2},ImGui::GetColorU32(edge));
        d.AddRectFilled({a.x+1,y-1},{x,y+1},ImGui::GetColorU32(ImVec4{.065f,.147f,.215f,1}));
        d.AddRectFilled({x-3,y-8},{x+3,y+8},ImGui::GetColorU32(edge));
        d.AddRectFilled({x-2,y-7},{x+2,y+7},ImGui::GetColorU32(
            ImGui::IsItemActive() || ImGui::IsItemHovered() ? blue : ImVec4{.3f,.3f,.3f,1}));
    }
    ImGui::PopID();
    return {typed || moved, committed || released};
}
} // namespace nane::studio
