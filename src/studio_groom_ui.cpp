#include "character_studio_shell.hpp"

#include <algorithm>
#include <glm/glm.hpp>
#include <imgui.h>

namespace nane {
namespace {
constexpr auto panel_flags=ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
constexpr ImVec4 accent{.40F,.81F,.86F,1};
constexpr ImVec4 danger{1.F,.52F,.39F,1};
constexpr std::array style_labels{"Side part","Brushed back","Low ponytail","High ponytail",
    "Single braid","Twin braids","Waves","Top knot","Short crop","Buzz cut","Bare"};
static_assert(style_labels.size()==hair::presets.size());
constexpr std::array region_labels{"Scalp","Brows","Upper lashes","Lower lashes",
    "Moustache","Beard","Sideburns","Chin"};
static_assert(region_labels.size()==hair::zones.size());
const char* label(const hair::Layer& layer) {
    const auto i=hair::Id(layer.zone);
    return layer.id==hair::zones[i]?region_labels[i]:layer.id.c_str();
}

void bounds(float x,float y,float w,float h) {
    ImGui::SetNextWindowPos({x,y});
    ImGui::SetNextWindowSize({w,h});
}

void choose(StudioGroom& g,int n) {
    g.selected=n;
    g.simulation_panel=false;
    g.guide=-1;
    g.adjustment={};
}

template<class Value,class F>
void edit(StudioGroom& g,Value& v,F fn) {
    const auto before=v;
    if (!fn()) return;
    if (!g.before_drag) {
        const auto after=v;
        v=before;
        g.before_drag=g.design;
        v=after;
    }
    g.result.reset();
    g.review_current=false;
}

void parameters(StudioGroom& g) {
    using namespace hair;
    auto& d=g.design;
    auto slider=[&](const char* label,float& p,float a,float b,const char* format="%.2f") {
        edit(g,p,[&]{return ImGui::SliderFloat(label,&p,a,b,format,ImGuiSliderFlags_AlwaysClamp);});
    };
    auto check=[&](const char* label,bool& v) {
        edit(g,v,[&]{return ImGui::Checkbox(label,&v);});
    };
    ImGui::PushItemWidth(-112.F);
    if (!g.simulation_panel && !d.layers.empty()) {
        auto& l=d.layers.at(g.selected);
        const bool scalp=l.zone==Zone::scalp;
        ImGui::TextColored(accent,"%s",label(l));
        if (l.id!=zones[Id(l.zone)]) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s",region_labels[Id(l.zone)]);
        }
        check("Enabled",l.enabled);
        ImGui::SameLine();
        ImGui::Checkbox("Solo guides",&g.solo);
        ImGui::BeginDisabled(!l.enabled);
        check("Bake this layer into maps",l.texture_only);
        if (scalp) {
            edit(g,l.form,[&]{
                int f=int(l.form);
                if (!ImGui::Combo("Shape",&f,forms.data(),int(forms.size()))) return false;
                l.form=Form(f);
                return true;
            });
        }
        slider("Length",l.length,.1F,scalp?450.F:100.F,"%.1f mm");
        slider("Thickness",l.thickness,15,220,"%.0f um");
        if (!scalp) {
            ImGui::BeginDisabled(!d.tressfx || d.surface_only || l.texture_only);
            edit(g,l.attached_fibers,[&]{return ImGui::SliderInt("Facial fibers",&l.attached_fibers,0,8,"%d",ImGuiSliderFlags_AlwaysClamp);});
            ImGui::EndDisabled();
        }
        slider("Density",l.density,0,2);
        slider("Lock width",l.width,.15F,3);
        slider("Lift",l.lift,-2,scalp?60.F:8.F,"%.1f mm");
        slider("Sweep",l.sweep,-1,1);
        slider("Curl",l.curl,-30,30,"%.1f mm");
        slider("Hairline",l.hairline,-20,25,"%.1f mm");
        if (scalp) {
            slider("Part",l.part,-1,1);
            slider("Whorl",l.whorl,-1,1);
            slider("Edge fade",l.fade,2,60,"%.0f mm");
            slider("Waves",l.turns,0,10);
            slider("Clumping",l.clump,0,1);
            slider("Flyaways",l.flyaways,0,1);
            check("Undercut",l.undercut);
            if (l.form==Form::braid || l.form==Form::ponytail || l.form==Form::bun) {
                ImGui::SeparatorText("Ties and braids");
                edit(g,l.lanes,[&]{return ImGui::SliderInt("Sections",&l.lanes,1,12,"%d",ImGuiSliderFlags_AlwaysClamp);});
                slider("Tie height",l.tie,-1,1);
                slider("Radius",l.radius,2,40,"%.1f mm");
                if (l.form==Form::braid) {
                    slider("Braid pitch",l.pitch,18,240,"%.1f mm");
                    check("Weave from scalp",l.woven);
                }
            }
        }
        edit(g,l.color,[&]{return ImGui::ColorEdit3("Roots",&l.color.x,ImGuiColorEditFlags_NoInputs);});
        ImGui::SameLine();
        edit(g,l.tip,[&]{return ImGui::ColorEdit3("Tips",&l.tip.x,ImGuiColorEditFlags_NoInputs);});
        slider("Tip dye",l.dye,0,1);
        slider("Stiffness",l.stiffness,0,1);
        slider("Gravity",l.gravity,0,3);
        ImGui::EndDisabled();
    } else if (!g.simulation_panel) ImGui::TextWrapped("Choose a style or add a region to start.");
    if (!g.simulation_panel) {
        ImGui::PopItemWidth();
        return;
    }
    ImGui::SeparatorText("Authoring");
    edit(g,d.steps,[&]{return ImGui::SliderInt("Steps",&d.steps,0,120,"%d",ImGuiSliderFlags_AlwaysClamp);});
    check("Collisions",d.collisions);
    if (g.result) {
        ImGui::TextDisabled("%u points    %.2f%% max stretch",g.result->particles,static_cast<double>(g.result->max_stretch)*100.0);
    }
    ImGui::SeparatorText("Bake");
    edit(g,d.quality,[&]{return ImGui::Combo("Quality",&d.quality,"Draft\0Standard\0Fine\0");});
    slider("SPOM",d.relief,0,4,"%.2f mm");
    check("Bake fibers into maps",d.surface_only);
    ImGui::TextWrapped("Short hair uses a scalp surface. Ties and long braids keep their volume.");
    ImGui::SeparatorText("In-game hair");
    ImGui::BeginDisabled(d.surface_only);
    check("TressFX in game",d.tressfx);
    if (d.tressfx) {
        edit(g,d.tressfx_points,[&]{
            constexpr std::array samples{0,8,16,32};
            int option=int(std::ranges::find(samples,d.tressfx_points)-samples.begin());
            if (!ImGui::Combo("Points per guide",&option,"Auto\0" "8\0" "16\0" "32\0")) return false;
            d.tressfx_points=samples.at(option);
            return true;
        });
        edit(g,d.followers,[&]{return ImGui::SliderInt("Followers",&d.followers,0,4,"%d",ImGuiSliderFlags_AlwaysClamp);});
        slider("Wind",d.wind,0,32);
        slider("Damping",d.damping,0,1);
        slider("Simulate within",d.simulation_distance,.25F,100,"%.1f m");
        edit(g,d.fibers,[&]{return ImGui::SliderInt("Fibers per guide",&d.fibers,0,32,"%d",ImGuiSliderFlags_AlwaysClamp);});
        slider("Draw fibers within",d.fiber_distance,.25F,20,"%.2f m");
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Free locks move near the camera. Beyond the cutoff the mesh follows the skeleton.");
    ImGui::PopItemWidth();
}
} // namespace

void CharacterStudioShell::draw_groom(ICharacterStudioTool& tool,CharacterToolFrameActions& actions) {
    auto& g=*groom_;
    using Json=nlohmann::json;
    auto command=[&](const Json& input) {
        try {
            g.error.clear();
            groom_command(input);
            return true;
        } catch (const std::exception& ex) { g.error=ex.what(); return false; }
    };
    auto& layers=g.design.layers;
    g.selected=std::clamp(g.selected,0,std::max(0,int(layers.size())-1));
    const auto& vp=*ImGui::GetMainViewport();
    const auto p=vp.Pos,size=vp.Size;
    const bool narrow=size.x<870;
    const float header=ImGui::GetFrameHeight()+16+(narrow?ImGui::GetFrameHeightWithSpacing():0.F);
    const float left=std::clamp(size.x*.155F,152.F,248.F),right=std::clamp(size.x*.26F,272.F,400.F);
    const float width=std::max(80.F,size.x-left-right-4),height=std::max(80.F,size.y-header-2);
    bool bake=false,remove=false,cancel=false,preview=false,restore=false;
    bounds(p.x,p.y,size.x,header);
    if (ImGui::Begin("##GroomHeader",nullptr,panel_flags)) {
        ImGui::TextColored(accent,"GROOM");
        ImGui::SameLine();
        ImGui::BeginDisabled(g.undo.empty());
        if (ImGui::Button("Undo")) command({{"action","undo"}});
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(g.redo.empty());
        if (ImGui::Button("Redo")) command({{"action","redo"}});
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Simulate")) command({{"action","simulate"}});
        ImGui::SameLine();
        ImGui::BeginDisabled(layers.empty() || g.review_current);
        preview=ImGui::Button(groom_review_?"Update preview":"Preview");
        ImGui::EndDisabled();
        if (groom_review_) {
            ImGui::SameLine();
            restore=ImGui::Button("Original");
        }
        ImGui::SameLine();
        ImGui::Checkbox("Auto",&g.auto_fit);
        ImGui::SameLine();
        ImGui::Checkbox("Guides",&g.overlay);
        ImGui::SameLine();
        if (ImGui::Button("Back view")) {
            orbit_azimuth_=glm::radians(183.F);
            update_orbit_camera();
        }
        if (!narrow) ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(size.x-260.F,ImGui::GetCursorPosX()));
        ImGui::BeginDisabled(layers.empty());
        ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.11F,.40F,.44F,1));
        bake=ImGui::Button("Bake & return");
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Remove")) ImGui::OpenPopup("Remove groom?");
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) g.ask_close=true;
        if (g.ask_close) {
            g.ask_close=false;
            if (g.dirty || g.before_drag) ImGui::OpenPopup("Discard draft?");
            else cancel=true;
        }
        for (const bool discard:{true,false}) {
            if (!ImGui::BeginPopupModal(discard?"Discard draft?":"Remove groom?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) continue;
            ImGui::TextUnformatted(discard?"Discard unsaved guide changes?":"Restore the previous hair system in the preview?");
            if (ImGui::Button(discard?"Discard":"Restore")) {
                cancel=discard;
                remove=!discard;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep editing")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    g.selected=std::clamp(g.selected,0,std::max(0,int(layers.size())-1));
    bounds(p.x,p.y+header+2,left,height);
    if (ImGui::Begin("##GroomLayers",nullptr,panel_flags)) {
        ImGui::SeparatorText("Styles");
        for (std::size_t i=0;i<hair::presets.size();++i) {
            if (ImGui::Selectable(style_labels[i])) {
                if (command({{"action","preset"},{"preset",hair::presets[i]}})) choose(g,0);
            }
        }
        ImGui::SeparatorText("Layers");
        for (std::size_t i=0;i<layers.size();++i) {
            const auto& l=layers[i];
            ImGui::PushID(int(i));
            if (!l.enabled) ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(label(l),g.selected==int(i))) choose(g,int(i));
            if (!l.enabled) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        if (ImGui::Button("+ Region")) ImGui::OpenPopup("Regions");
        if (ImGui::BeginPopup("Regions")) {
            for (std::size_t k=0;k<hair::zones.size();++k) if (ImGui::MenuItem(region_labels[k])) {
                const auto z=hair::zones[k];
                std::string id=z;
                for (int i=2;std::ranges::find(layers,id,&hair::Layer::id)!=layers.end();++i)
                    id=std::string(z)+"_"+std::to_string(i);
                if (command({{"action","add"},{"layer",id},{"settings",{{"zone",z}}}})) choose(g,int(layers.size())-1);
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(layers.empty());
        if (ImGui::Button("Drop") && !layers.empty() &&
            command({{"action","drop"},{"layer",layers[g.selected].id}})) choose(g,0);
        ImGui::EndDisabled();
        ImGui::SeparatorText("Review light");
        ImGui::PushItemWidth(-42.F);
        int lights=g.lighting;
        float yaw=g.light_yaw;
        const bool rig_changed=ImGui::Combo("Rig",&lights,"Studio\0Portrait\0Rim\0");
        if (ImGui::SliderFloat("Yaw",&yaw,-180,180,"%.0f deg",ImGuiSliderFlags_AlwaysClamp) || rig_changed)
            set_groom_lighting(lights,yaw);
        ImGui::PopItemWidth();
        ImGui::SeparatorText("Local edit");
        if (g.guide<0 || layers.empty()) ImGui::TextWrapped("Click a visible guide to adjust one lock.");
        else {
            auto& e=g.adjustment;
            ImGui::Text("Guide %d",g.guide);
            ImGui::PushItemWidth(-50.F);
            for (int i=0;i<3;++i) {
                constexpr std::array labels{"X","Y","Z"};
                ImGui::SliderFloat(labels[i],&e.offset[i],-50.F,50.F,"%.1f mm",ImGuiSliderFlags_AlwaysClamp);
            }
            ImGui::SliderFloat("At",&e.at,.01F,1.F,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Scale",&e.scale,0,2,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Width",&e.width,.1F,3,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopItemWidth();
            ImGui::Checkbox("Pin",&e.pin);
            if (ImGui::Button("Apply edit") && command({{"action","edit"},{"layer",layers[g.selected].id},
                {"edit",{{"guide",g.guide},{"offset_mm",{e.offset.x,e.offset.y,e.offset.z}},
                {"at",e.at},{"scale",e.scale},{"width",e.width},{"pin",e.pin}}}})) e={};
            ImGui::SameLine();
            if (ImGui::Button("Clear")) choose(g,g.selected);
        }
    }
    ImGui::End();
    bounds(p.x+size.x-right,p.y+header+2,right,height);
    if (ImGui::Begin("##GroomSettings",nullptr,panel_flags)) {
        if (!g.error.empty()) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(danger,"%s",g.error.c_str());
            ImGui::PopTextWrapPos();
        }
        if (groom_review_) {
            const auto& stats=groom_review_->stats;
            ImGui::TextColored(g.review_current?accent:danger,"%s   %u tris   %.1f MiB",
                g.review_current?"Preview":"Outdated preview",stats.triangles,stats.texture_bytes/1048576.);
            if (stats.moving_guides) ImGui::TextDisabled("TressFX   %u x %u points   %u %s",
                stats.moving_guides,stats.moving_points,stats.followers,stats.followers==1?"follower":"followers");
            if (stats.colliders) ImGui::TextDisabled("Animated colliders   %u",stats.colliders);
            if (g.simulation_panel) {
                ImGui::TextDisabled("%u baked fibers   %u GPU max",stats.projected_fibers,stats.runtime_fibers);
                if (stats.moving_guides || stats.runtime_fibers) {
                    auto view=renderer_.hair_render_settings();
                    const auto counters=renderer_.hair_draw_stats();
                    ImGui::Text("Preview only   /   %llu GPU fibers",
                                static_cast<unsigned long long>(counters.fibers));
                    bool changed=false;
                    for (const auto mode:{HairMode::mesh,HairMode::motion,HairMode::full}) {
                        if (mode!=HairMode::mesh) ImGui::SameLine();
                        const auto* text=mode==HairMode::mesh?"Mesh":mode==HairMode::motion?"Motion":"Full";
                        if (ImGui::RadioButton(text,mode==view.mode)) {
                            view.mode=mode;
                            changed=true;
                        }
                    }
                    if (view.mode==HairMode::full && stats.runtime_fibers) {
                        float percent=view.fiber_fraction*100.F;
                        if (ImGui::SliderFloat("GPU detail",&percent,0.F,100.F,"%.0f%%",ImGuiSliderFlags_AlwaysClamp)) {
                            view.fiber_fraction=percent*.01F;
                            changed=true;
                        }
                    }
                    if (changed && !renderer_.set_hair_render_settings(view))
                        g.error="Hair mode disabled at startup.";
                }
            }
        } else ImGui::TextDisabled("Original model   /   Preview to see the bake");
        if (g.result) ImGui::TextDisabled("%zu guides    %u contacts",g.result->guides.size(),g.result->contacts);
        g.selected=std::clamp(g.selected,0,std::max(0,int(layers.size())-1));
        const float tab=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5F;
        for (int i=0;i<2;++i) {
            const bool selected=g.simulation_panel==(i==1);
            if (i) ImGui::SameLine();
            if (selected) ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.11F,.40F,.44F,1));
            if (ImGui::Button(i?"Simulation & bake":"Layer",{tab,ImGui::GetFrameHeight()+5.F}))
                g.simulation_panel=i==1;
            if (selected) ImGui::PopStyleColor();
        }
        if (ImGui::BeginChild(g.simulation_panel?"##simulation":"##layer")) parameters(g);
        ImGui::EndChild();
    }
    ImGui::End();
    if (g.before_drag && !ImGui::IsAnyItemActive()) {
        auto updated=std::move(g.design);
        g.design=std::move(*g.before_drag);
        g.change(std::move(updated));
        g.error.clear();
    }
    if (g.auto_fit && !g.before_drag && !g.result && !layers.empty() && g.error.empty())
        command({{"action","simulate"}});
    bounds(p.x+left+2,p.y+header+2,width,height);
    draw_viewport_panel(tool,actions);
    if (cancel) close_groom();
    else if (bake || remove) command({{"action",bake?"bake":"remove"}});
    else if (preview || restore) command({{"action",preview?"preview":"restore"}});
}
} // namespace nane
