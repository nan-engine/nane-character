#include "studio_tailoring.hpp"
#include "studio_widgets.hpp"
#include "render_gui.hpp"
#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commdlg.h>

namespace nane {
using namespace tailoring;
void StudioTailoring::init(Body body,Outfit items) {
    sim.set_body(std::move(body));
    outfit=std::move(items);
    choose(outfit.empty()?0:outfit.front().pattern.slot);
}
void StudioTailoring::prepare_atlas(RenderGui& gui,RenderPreview& preview) {
    if (!preview.valid()) atlas_=0;
    if ((!refresh_atlas_ && (preview.valid() || atlas_error_)) || change_) return;
    refresh_atlas_=false;
    atlas_=0;
    atlas_error_=true;
    try {
        constexpr Id size=1024;
        lining_uv_.resize(sim.sheet().points.size());
        IconRgbaImage pixels{size,size,preview_atlas(pattern,sim.sheet(),size,uv_,lining_uv_)};
        support_uv_.clear();
        support_details_={};
        // Stack material atlases to keep the entire outfit in one GUI draw.
        // Geometry and UVs use exactly the same layer order as contact.
        const auto count=1+std::ranges::count_if(outfit,[&](const auto& g){return below(g.pattern.slot,pattern.slot);});
        pixels.pixels.reserve(size*size*4*count);
        texel_=.5f/(size*float(count));
        for (auto& uv:uv_) uv.y/=float(count);
        for (auto& uv:lining_uv_) uv.y/=float(count);
        for (const auto& g:outfit) if (below(g.pattern.slot,pattern.slot)) {
            std::vector<V2> local_uv;
            const auto tile=preview_atlas(g.pattern,g.sheet,size,local_uv);
            for (auto uv:local_uv) support_uv_.push_back({uv.x,(uv.y+float(pixels.height/size))/float(count)});
            pixels.pixels.insert(pixels.pixels.end(),tile.begin(),tile.end());
            pixels.height+=size;
        }
        // Hardware on a previously baked boot stays visible when fitting
        // trousers. Only the shell participates in the cloth contact BVH.
        Id layer=1;
        for (const auto& g:outfit) if (below(g.pattern.slot,pattern.slot)) {
            if (has_details(g.pattern)) {
                ClothShell rest;
                rest.build(g.pattern,g.sheet);
                auto mesh=garment_details(g.pattern,g.sheet,rest,g.skin);
                const Id first=Id(support_details_.vertices.size());
                for (auto v:mesh.vertices) {
                    v.p*=sim.body().height/g.pattern.height;
                    support_uv_.push_back({v.uv.x,(1-v.uv.y+float(layer))/float(count)});
                    support_details_.vertices.push_back(v);
                }
                for (auto t:mesh.faces) {
                    for (auto& i:t) i+=first;
                    support_details_.faces.push_back(t);
                }
            }
            ++layer;
        }
        RenderPreview next;
        std::string issue;
        if (gui.upload(next,pixels,"Tailor fabric atlas",issue)) {
            // The upload fence covers all earlier GUI uses on the graphics
            // queue. The shell keeps the last atlas alive after the room closes.
            preview.destroy(true);
            preview=std::move(next);
            atlas_=preview.imgui_id();
            atlas_error_=false;
        } else error=issue;
    } catch (const std::exception& e) {error=e.what();}
}
void StudioTailoring::choose(Id slot) {
    if (slot>=slots.size()) throw std::runtime_error("Unknown slot.");
    const auto* g=find(outfit,slot);
    if (!g) start(draft(sim.body(),defaults[slot]));
    else {
        auto p=g->pattern;
        resize(p,sim.body().height);
        start(std::move(p),g);
    }
}
void StudioTailoring::select(Id i) {
    piece_=i;
    station_=0;
    selected_.reset();
    pending_.reset();
    moving_.reset();
    cut_start_.reset();
    cut_active_=false;
    flare_=1;
}
void StudioTailoring::start(Pattern p,const Garment* resume) {
    validate(p);
    fit_mode();
    sim.layers(outfit,p.slot);
    sim.reset(p,resume);
    manual_.clear();
    auto_.clear();refresh_details_=true;
    if (resume && resume->hand_weights) manual_=resume->skin;
    corrected_=true;
    samples_={};
    for (const auto& g:outfit) samples_.at(g.pattern.slot)=g.drapes;
    samples_.at(p.slot)=resume?resume->drapes:Drapes{};
    joint_=sim.body().soma?0:1;
    pattern=std::move(p);
    refresh_atlas_=true;
    auto skirt=std::ranges::find_if(pattern.panels,[](const auto& a){return a.sector>0 || a.hoop>0;});
    select(skirt==pattern.panels.end()?0:Id(skirt-pattern.panels.begin()));
    match_material_=pattern.slot==3;
    play=!resume && !pattern.formed;
    dirty=false;
    clock_=0;
    held_.reset();
    change_.reset();
    undo_.clear();redo_.clear();
    layout_.clear();pan_={};zoom_=1;
    angle_=pattern.slot==2 && pattern.panels[0].back?2.9f:.23f;
    focus_={0.f,sim.body().height*.5f,0.f};
    pitch_=.025f;
    scale_=1.f;
    if (pattern.slot>=3) {
        V3 lo(10),hi(-10);
        for (auto v:sim.sheet().positions) {lo=glm::min(lo,v);hi=glm::max(hi,v);}
        focus_=(lo+hi)*.5f;
        scale_=std::clamp(.74f*sim.body().height/std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z,.1f}),1.f,6.f);
        if (pattern.slot==3) {angle_=.65f;pitch_=.27f;}
    }
    error.clear();
}
Outfit StudioTailoring::finish(Result result) const {
    auto out=outfit;
    if (result==Result::remove) std::erase_if(out,[&](auto& g){return g.pattern.slot==pattern.slot;});
    else {
        if (change_) throw std::runtime_error("Finish the current edit first.");
        if (!manual_.empty()) replace(out,Garment{pattern,sim.sheet(),manual_,true});
        else replace(out,sim.bake(pattern));
    }
    for (auto& g:out) g.drapes=samples_.at(g.pattern.slot);
    return out;
}
void StudioTailoring::remember() {
    if (!change_) change_=Snapshot{pattern,sim.sheet(),manual_,samples_};
}
void StudioTailoring::abort(const std::string& message) {
    fit_mode();
    auto_.clear();refresh_details_=true;
    if (change_) {
        pattern=std::move(change_->pattern);
        manual_=std::move(change_->manual);
        samples_=std::move(change_->samples);
        Garment g{pattern,std::move(change_->sheet),{}};
        sim.layers(outfit,pattern.slot);
        sim.reset(pattern,&g);
        change_.reset();
    }
    error=message;
    select(std::min(piece_,Id(pattern.panels.size()-1)));
    play=false;
    held_.reset();
    sim.release();
}
void StudioTailoring::commit(bool rebuild,bool preserve) {
    if (!change_) return;
    try {
        validate(pattern);
        report_.reset();
        auto_.clear();refresh_details_=true;
        if (pattern.slot!=change_->pattern.slot) {
            sim.layers(outfit,pattern.slot);
            refresh_atlas_=true;
        }
        if (rebuild || pattern.slot!=change_->pattern.slot) samples_.at(pattern.slot).clear();
        if (rebuild) {
            manual_=sim.recut(pattern,change_->pattern,change_->sheet,change_->manual,preserve);
            refresh_atlas_=true;
            play=!pattern.formed;
            layout_.clear();
        } else {
            Garment g{pattern,sim.sheet(),{}};
            for (Id i=0;i<pattern.panels.size();++i) {
                const auto& a=pattern.panels[i].fabric;
                const auto& b=change_->pattern.panels[i].fabric;
                if (a.thickness!=b.thickness || a.lining!=b.lining || a.fill!=b.fill || a.quilt!=b.quilt) {
                    g.sheet.gauge.clear();
                    g.sheet.loft.clear();
                    break;
                }
            }
            sim.reset(pattern,&g);
        }
        undo_.push_back(std::move(*change_));
        if (undo_.size()>16) undo_.pop_front();
        redo_.clear();
        change_.reset();
        dirty=true;
        error.clear();
    } catch (const std::exception& e) {abort(e.what());}
}
void StudioTailoring::recut(Pattern next,bool preserve) {
    validate(next);
    fit_mode();
    remember();
    pattern=std::move(next);
    select(std::min(piece_,Id(pattern.panels.size()-1)));
    commit(true,preserve);
    if (!error.empty()) throw std::runtime_error(error);
}
void StudioTailoring::history(bool back) {
    auto& source=back?undo_:redo_;
    auto& dest=back?redo_:undo_;
    if (source.empty() || change_) return;
    dest.push_back({pattern,sim.sheet(),manual_,samples_});
    report_.reset();
    pattern=std::move(source.back().pattern);
    manual_=std::move(source.back().manual);
    samples_=std::move(source.back().samples);
    auto_.clear();refresh_details_=true;
    refresh_atlas_=true;
    Garment g{pattern,std::move(source.back().sheet),{}};
    source.pop_back();
    sim.layers(outfit,pattern.slot);
    sim.reset(pattern,&g);
    if (testing_) {
        painter_.build(sim.sheet());
        sampled_.reset();
        retest(false);
    }
    select(std::min(piece_,Id(pattern.panels.size()-1)));
    layout_.clear();
    play=false;
    dirty=true;
    error.clear();
}
void StudioTailoring::set_pin(Id i,V3 target,bool toggle) {
    auto v=sim.sheet().points.at(i);
    remember();
    auto& pins=pattern.pins;
    auto it=std::ranges::find_if(pins,[&](auto pin){return pin.panel==v.panel && glm::length(pin.local-v.local)<pattern.spacing*.72f;});
    if (it!=pins.end() && toggle) pins.erase(it);
    else if (it!=pins.end()) it->target=target;
    else pins.push_back({v.panel,v.local,target});
    commit(false);
}
} // namespace nane

namespace nane {
namespace {
namespace fs=std::filesystem;
fs::path file_dialog(bool save,bool image=false) {
    std::array<wchar_t,32768> buffer{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=GetActiveWindow();
    dialog.lpstrFile=buffer.data();
    dialog.nMaxFile=DWORD(buffer.size());
    dialog.lpstrFilter=image ? L"Fabric swatches\0*.png;*.jpg;*.jpeg;*.bmp\0\0" :
                               L"Studio pattern\0*.pattern.json;*.json\0\0";
    dialog.lpstrDefExt=L"pattern.json";
    dialog.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    return (save?GetSaveFileNameW(&dialog):GetOpenFileNameW(&dialog)) ? fs::path(buffer.data()):fs::path{};
}
bool toggle_button(const char* name,bool selected) {
    if (selected) ImGui::PushStyleColor(ImGuiCol_Button,studio::accent);
    const auto pressed=ImGui::Button(name);
    if (selected) ImGui::PopStyleColor();
    return pressed;
}
void same() {ImGui::SameLine(0,5);}
ImVec2 screen(V2 v) {return {v.x,v.y};}
V2 point(ImVec2 v) {return {v.x,v.y};}
ImU32 rgb(V3 c,float alpha=1) {return ImGui::ColorConvertFloat4ToU32({c.r,c.g,c.b,alpha});}
constexpr auto cyan=IM_COL32(99,198,236,255);
constexpr auto gold=IM_COL32(255,183,80,255);
constexpr auto ink=IM_COL32(210,216,223,255);
constexpr auto dim=IM_COL32(124,139,152,255);
constexpr auto paper=IM_COL32(18,23,29,255);
constexpr auto grid=IM_COL32(35,41,48,255);
void title(const char* text) { ImGui::TextColored(studio::blue,"%s",text); }
}
StudioTailoring::Result StudioTailoring::draw(float seconds) {
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{12,10});
    ImGui::Begin("Tailoring##room",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    auto result=Result::editing;
    const auto& io=ImGui::GetIO();
    const bool shortcut=!io.WantTextInput && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
    if (!pattern.formed && shortcut && (!testing_ || physical_) && ImGui::IsKeyPressed(ImGuiKey_Space,false)) play=!play;
    if (shortcut && ImGui::IsKeyPressed(ImGuiKey_Escape,false)) {
        if (pending_ || cut_start_) {pending_.reset();cut_start_.reset();}
        else if (testing_ && !stroke_) fit_mode();
        else if (!stroke_) ask_close=true;
    }
    if (shortcut && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z,false)) history(!io.KeyShift);
    if (shortcut && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y,false)) history(false);
    ImGui::AlignTextToFramePadding();title("TAILOR");same();
    if (ImGui::Button("New pattern")) ImGui::OpenPopup("patterns");
    if (ImGui::BeginPopup("patterns")) {
        for (Id i=0;i<styles.size();++i)
            if (ImGui::MenuItem(styles[i])) {
                try {next_=draft(sim.body(),i);} catch (const std::exception& e){error=e.what();}
            }
        ImGui::EndPopup();
    }
    same();
    if (ImGui::Button("Open...")) {
        try {
            const bool grade=!io.KeyShift;
            auto name=file_dialog(false);
            if (!name.empty()) next_=fit_pattern(read_file(name),sim.body(),grade);
        } catch (const std::exception& e) {error=e.what();}
    }
    ImGui::SetItemTooltip("Fit measured patterns to this body. Shift + Open scales by height only.");
    same();
    if (ImGui::Button("Save pattern...") || (shortcut && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S,false))) {
        try {
            const auto name=file_dialog(true);
            if (!name.empty()) {save_pattern(name,pattern,sim.body());error.clear();}
        } catch (const std::exception& e) {error=e.what();}
    }
    same();
    ImGui::BeginDisabled(undo_.empty());
    if (ImGui::Button("Undo")) history(true);
    ImGui::EndDisabled();same();
    ImGui::BeginDisabled(redo_.empty());
    if (ImGui::Button("Redo")) history(false);
    ImGui::EndDisabled();
    same();
    ImGui::BeginDisabled(pattern.formed || (testing_ && !physical_));
    if (toggle_button(play?"Pause":"Simulate",play)) play=!play;
    same();
    if (ImGui::Button("Step")) {
        try {play=false;advance();} catch (const std::exception& e){abort(e.what());}
    }
    ImGui::EndDisabled();
    same();
    if (testing_) {
        if (ImGui::Button("Reset pose")) retest(false);
    } else if (ImGui::Button("Reset fit")) {remember();commit(true,false);}
    if (ImGui::GetWindowWidth()<1000) ImGui::NewLine();
    else ImGui::SameLine(std::max(ImGui::GetCursorPosX()+690.f,ImGui::GetWindowWidth()-328.f));
    ImGui::BeginDisabled(!find(outfit,pattern.slot));
    if (ImGui::Button("Remove item")) ImGui::OpenPopup("Remove item?");
    ImGui::EndDisabled();
    same();
    if (ImGui::Button("Cancel")) ask_close=true;
    same();
    ImGui::PushStyleColor(ImGuiCol_Button,{.07f,.32f,.39f,1});
    if (ImGui::Button("Bake & return",{142,0})) result=Result::bake;
    ImGui::PopStyleColor();
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::BeginDisabled(sim.body().rig.empty() || change_.has_value());
    if (toggle_button(testing_?"Back to fit":"Pose & weights",testing_)) {
        try {
            if (testing_) fit_mode();
            else test_pose(0,1,false,false,joint_);
        } catch (const std::exception& e) {abort(e.what());}
    }
    ImGui::EndDisabled();same();
    if (testing_) {
        for (Id i=0;i<poses.size();++i) {
            if (i==clip_pose && clip_.name.empty()) continue;
            if (toggle_button(poses[i],pose_==i)) {
                try {test_pose(i,blend_,physical_,heat_,joint_);} catch (const std::exception& e) {abort(e.what());}
            }
            same();
        }
        if (toggle_button("Skin only",!physical_ && !corrected())) {physical_=corrected_=false;retest(false);} same();
        if (!samples().empty()) {
            if (toggle_button("Baked poses",corrected())) {physical_=false;corrected_=true;retest(false);}
            same();
        }
        ImGui::BeginDisabled(pattern.formed);
        if (toggle_button("Cloth",physical_)) {physical_=true;retest(false);}
        ImGui::EndDisabled();same();
        if (toggle_button("Weights",heat_)) {heat_=!heat_;strain_=thickness_map_=false;} same();
        ImGui::Checkbox("Mesh",&wire_);same();
        if (ImGui::Checkbox("Strain",&strain_) && strain_) heat_=thickness_map_=false;
    } else {
    ImGui::TextDisabled("View");same();
    constexpr std::array modes{"Split","Pattern","3D fit"};
    for (int i=0;i<3;++i) {
        if (toggle_button(modes[i],view_==i)) view_=i;
        same();
    }
    ImGui::TextDisabled("   |   ");same();
    constexpr std::array tools{"Edit","+ Point","Hole","Slit","Sew","Unpick"};
    for (int i=0;i<6;++i) {
        if (toggle_button(tools[i],int(tool_)==i)) {
            tool_=Tool(i); pending_.reset();cut_start_.reset();
        }
        same();
    }
    if (tool_==Tool::sew) {ImGui::Checkbox("Reverse",&reverse_);same();}
    if (tool_==Tool::slit) {
        ImGui::SetNextItemWidth(100);
        float mm=opening_*1000;
        if (ImGui::DragFloat("Slit mm",&mm,.2f,1,100,"%.1f",ImGuiSliderFlags_AlwaysClamp)) opening_=mm*.001f;
        same();
    }
    ImGui::TextDisabled("   |   ");same();
    if (toggle_button("Pull",tool_==Tool::move && !pin_mode_)) {
        tool_=Tool::move;pin_mode_=false;pending_.reset();cut_start_.reset();
    }
    same();if (toggle_button("Pin",tool_==Tool::move && pin_mode_)) {
        tool_=Tool::move;pin_mode_=true;pending_.reset();cut_start_.reset();
    }
    compact_=ImGui::GetWindowWidth()<1060;
    if (!compact_) {
        same();
        if (ImGui::Checkbox("Strain",&strain_) && strain_) thickness_map_=false;
        same();ImGui::Checkbox("Mesh",&wire_);
    }
    }
    ImGui::Separator();
    if (pattern.formed) play=false;
    if ((play && !cut_start_ && !moving_) || held_) {
        clock_=std::min(clock_+seconds*180.f,4.f);
        try {
            // Keep the integrator's fixed dt. Return control to the brush
            // between expensive steps when multiple layers are moving.
            const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(8);
            while (clock_>=1) {
                advance();
                clock_-=1;
                if (std::chrono::steady_clock::now()>=until) break;
            }
        } catch (const std::exception& e) { abort(e.what()); }
    }
    hint_.clear();
    const auto avail=ImGui::GetContentRegionAvail();
    const float side=std::clamp(avail.x*.225f,278.f,365.f);
    const float w=std::max(96.f,avail.x-side-10.f);
    const float h=std::max(90.f,avail.y-2.f*ImGui::GetTextLineHeightWithSpacing()-10.f);
    if (view_!=2) {board({view_==1?w:std::floor(w*.49f),h});same();}
    if (view_!=1) {fitting({view_==2?w:w-std::floor(w*.49f)-5,h});same();}
    if (ImGui::BeginChild("##properties",{0,h})) {
        if (testing_) pose_controls(); else inspector();
    }
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::TextDisabled("%zu panels   /   %zu seams   /   %zu pins   /   %zu particles   /   %zu triangles   /   %.3f m/s",
        pattern.panels.size(),pattern.seams.size(),pattern.pins.size(),sim.sheet().positions.size(),sim.sheet().faces.size(),active().speed());
    if (!error.empty()) {
        ImGui::TextColored({1,.49f,.29f,1},"%s",error.c_str());same();
        if (ImGui::SmallButton("Dismiss")) error.clear();
    } else ImGui::TextUnformatted(hint_.empty()?"Space   Run / pause      Ctrl+Z   Undo      Ctrl+S   Save pattern      Bake & return   Apply to character":hint_.c_str());
    if (ask_close) {
        ask_close=false;
        if (dirty || change_) ImGui::OpenPopup("Discard fit?");
        else result=Result::discard;
    }
    if (ImGui::BeginPopupModal("Discard fit?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Discard this fitting session and keep the current outfit?");
        if (ImGui::Button("Keep editing")) ImGui::CloseCurrentPopup();
        same();
        if (ImGui::Button("Discard")) {result=Result::discard;ImGui::CloseCurrentPopup();}
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Remove item?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Remove the baked %s piece and its pattern?",slots[pattern.slot]);
        if (ImGui::Button("Keep")) ImGui::CloseCurrentPopup();
        same();
        if (ImGui::Button("Remove")) {result=Result::remove;ImGui::CloseCurrentPopup();}
        ImGui::EndPopup();
    }
    if (next_ || next_slot_) {
        bool load=!dirty;
        if (dirty) {
            ImGui::OpenPopup("Replace draft?");
            if (ImGui::BeginPopupModal("Replace draft?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted("Discard the current fit and open a different pattern?");
                if (ImGui::Button("Keep editing")) {next_.reset();next_slot_.reset();ImGui::CloseCurrentPopup();}
                same();
                if (ImGui::Button("Replace")) {load=true;ImGui::CloseCurrentPopup();}
                ImGui::EndPopup();
            }
        }
        if (load) {
            try { if (next_) start(std::move(*next_)); else choose(*next_slot_); }
            catch (const std::exception& e) {error=e.what();}
            next_.reset();next_slot_.reset();
        }
    }
    ImGui::End();
    return result;
}
} // namespace nane

namespace nane {
const GarmentDetails& StudioTailoring::detail_mesh() {
    if (refresh_details_) {
        details_=has_details(pattern)?garment_details(pattern,sim.sheet(),sim.shell(),weights()):GarmentDetails{};
        refresh_details_=false;
    }
    return details_;
}
void StudioTailoring::set_footwear(const Footwear& next) {
    if (testing() || !has_footwear(pattern)) throw std::runtime_error("Choose a shoe in bind pose.");
    auto cut=pattern;cut.footwear=next;
    validate(cut);
    remember();pattern.footwear=next;
    refresh_atlas_=true;
    commit(false);
    if (!error.empty()) throw std::runtime_error(error);
}
void StudioTailoring::footwear_controls() {
    auto& f=pattern.footwear;
    const auto slider=[&](const char* name,auto& value,float low,float high,bool integer=false) {
        float x=float(value);
        const auto edit=studio::parameter(name,&x,low,high,integer?"%.0f":"%.1f");
        if (edit.changed) {
            remember();
            x=std::isfinite(x)?std::clamp(x,low,high):float(value);
            value=static_cast<std::remove_reference_t<decltype(value)>>(integer?std::round(x):x);
            refresh_details_=true;
        }
        if (edit.finished && change_) commit(false);
    };
    const auto combo=[&](const char* name,Id& mode,const char* choices) {
        int i=int(mode);
        studio::property(name);
        if (ImGui::Combo("##style",&i,choices)) {remember();mode=Id(i);commit(false);}
    };
    const auto color=[&](const char* name,V3& value) {
        auto c=value;
        if (ImGui::ColorEdit3(name,&c.x,ImGuiColorEditFlags_NoInputs)) {
            remember();value=c;refresh_atlas_=true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && change_) commit(false);
    };
    if (ImGui::CollapsingHeader("Lacing",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("Lacing");
        combo("Pattern",f.lacing,"None\0Criss-cross\0Straight bars\0");
        if (f.lacing) {
            slider("Eyelet pairs",f.pairs,2,12,true);
            slider("Eyelet mm",f.eyelet,8,14);
            slider("Spread mm",f.spread,24,64);
            slider("Reach %",f.reach,55,100,true);
            slider("Cord mm",f.cord,2,6);
            bool tie=f.tie;
            if (ImGui::Checkbox("Tied bow",&tie)) {remember();f.tie=tie;commit(false);}
            color("Cord",f.lace);ImGui::SameLine();color("Hardware",f.metal);
        }
        ImGui::PopID();
    }
    if (ImGui::CollapsingHeader("Outsole tread",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("Outsole");
        combo("Layout",f.tread,"Smooth\0Chevron\0Staggered blocks\0");
        if (f.tread) {
            slider("Lug rows",f.rows,5,18,true);
            slider("Depth mm",f.depth,1,12);
            slider("Gap mm",f.gap,2,8);
            slider("Bevel mm",f.bevel,0,3);
            color("Rubber",f.rubber);
        }
        ImGui::PopID();
    }
    slider("Cuff mm",f.cuff,0,44);
    slider("Welt mm",f.welt,0,7);
    bool compact=f.compact;
    if (ImGui::Checkbox("Fewer segments",&compact)) {remember();f.compact=compact;commit(false);}
    ImGui::SetItemTooltip("Reduce cord, eyelet and leather subdivisions. Use Spacing for the shell.");
    const auto count=detail_mesh().faces.size();
    ImGui::TextDisabled("%zu detail / %zu total triangles",count,count+sim.shell().faces.size());
    const auto aim=[&](float pitch,float yaw) {
        V3 lo(10),hi(-10);
        for (Id i=0;i<sim.sheet().points.size();++i) {
            if (pattern.panels[sim.sheet().points[i].panel].leg<=0) continue;
            lo=glm::min(lo,sim.sheet().positions[i]);hi=glm::max(hi,sim.sheet().positions[i]);
        }
        if (lo.x<=hi.x) {
            focus_=.5f*(lo+hi);
            scale_=std::clamp(.8f*sim.body().height/std::max({hi.z-lo.z,hi.y-lo.y,.1f}),1.f,7.f);
            pitch_=pitch;angle_=yaw;
        }
    };
    if (ImGui::Button("View upper")) aim(.42f,.48f);
    ImGui::SameLine();
    if (ImGui::Button("View sole")) aim(-1.47f,0);
}
void StudioTailoring::inspector() {
    title("WARDROBE");
    for (Id i=0;i<slots.size();++i) {
        if (i && i!=3 && i!=5) same();
        ImGui::PushID(int(i));
        const std::string label=std::string(slots[i])+(find(outfit,i)?" *":"");
        if (toggle_button(label.c_str(),pattern.slot==i)) next_slot_=i;
        ImGui::PopID();
    }
    ImGui::SetItemTooltip("Open a slot. A star marks an existing garment.");
    studio::property("Bake into");
    if (ImGui::BeginCombo("##slot",slots[pattern.slot])) {
        for (Id i=0;i<slots.size();++i) if (ImGui::Selectable(slots[i],pattern.slot==i)) {
            remember();pattern.slot=i;commit(false);
        }
        ImGui::EndCombo();
    }
    if (find(outfit,pattern.slot)) ImGui::TextDisabled("Bake replaces the %s item.",slots[pattern.slot]);
    if (sim.body().soma) {
        if (!samples().empty())
            ImGui::TextWrapped("Captured folds need animation tracks. Include a take or pose clips to test them on the saved model.");
        if (ImGui::Checkbox("Keep full body",&bake_options.full_body)) dirty=true;
        ImGui::SetItemTooltip("Retain all skin triangles under clothing when baking. Fit tests always use the full body.");
        if (ImGui::Checkbox("Include pose test clips",&bake_options.pose_clips)) dirty=true;
        ImGui::SetItemTooltip("Add bind-to-pose and return clips for captured drapes to the published model.");
        if (!clip_.name.empty()) {
            if (ImGui::Checkbox("Include selected animation",&include_motion)) dirty=true;
            ImGui::SetItemTooltip("Save %s with the character. Cloth tracks are generated at export.",clip_.name.c_str());
        }
    }
    if (has_footwear(pattern)) footwear_controls();
    if (pattern.block && !measures(*pattern.block).empty()) {
        title("CUSTOM FIT");
        ImGui::TextDisabled("Millimetres at 178 cm / scaled to body");
        Id index=0;
        for (auto m:measures(*pattern.block)) {
            auto value=pattern.dimensions[index];
            const auto edit=studio::parameter(m.label,&value,m.low,m.high,"%.1f");
            if (edit.changed) {remember();pattern.dimensions[index]=value;}
            if (edit.finished && change_) {
                try {
                    pattern=resize_accessory(change_->pattern,sim.body(),pattern.dimensions);
                    commit(true,false);
                } catch (const std::exception& e) {abort(e.what());}
                return;
            }
            ++index;
        }
        if (pattern.formed) ImGui::TextWrapped("Shape held. Pull in 3D to sculpt. Test poses with baked weights.");
    }
    report_controls();
    ImGui::Separator();
    title("PATTERN PIECES");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##panels",pattern.panels[piece_].name.c_str())) {
        for (Id i=0;i<pattern.panels.size();++i) {
            ImGui::PushID(int(i));
            if (ImGui::Selectable(pattern.panels[i].name.c_str(),piece_==i)) {
                select(i);
                if (single_) {layout_.clear();pan_={};zoom_=1;}
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(pattern.panels.size()>=max_panels);
    const bool add=ImGui::Button("+ Panel");same();
    const bool copy=ImGui::Button("Duplicate");
    ImGui::EndDisabled();same();
    ImGui::BeginDisabled(pattern.panels.size()==1);
    const bool erase=ImGui::Button("Delete");
    ImGui::EndDisabled();
    if (add || copy || erase) {
        remember();
        if (erase) remove_ring(pattern,{piece_,0,0});
        else {
            auto panel=copy?pattern.panels[piece_]:draft(sim.body(),5).panels.front();
            auto number=pattern.panels.size()+1;
            do {panel.name=(copy?"Copy ":"Panel ")+std::to_string(number++);}
            while (std::ranges::find(pattern.panels,panel.name,&Panel::name)!=pattern.panels.end());
            panel.origin.z+=.035f;
            pattern.panels.push_back(std::move(panel));
        }
        select(Id(pattern.panels.size()-1));commit(true);return;
    }
    if (ImGui::Checkbox("Solo",&single_)) {layout_.clear();pan_={};zoom_=1;}
    same();ImGui::Checkbox("Snap 5 mm",&snap_);same();ImGui::Checkbox("Grid",&show_grid_);
    if (selected_) {
        const auto e=*selected_;
        const auto [a,b]=ends(pattern,e);
        ImGui::Text("Edge %u   %.1f cm",e.corner+1,double(glm::length(a-b)*100));
        if (ImGui::SmallButton("Delete point")) {
            remember();
            try {remove_corner(pattern,e);select(piece_);commit(true);}
            catch (const std::exception& ex) {abort(ex.what());}
            return;
        }
        if (e.ring) {
            same();
            if (ImGui::SmallButton("Fill hole")) {remember();remove_ring(pattern,e);select(piece_);commit(true);return;}
        }
        const auto seam=std::ranges::find_if(pattern.seams,[&](auto s){return s.a==e || s.b==e;});
        if (seam!=pattern.seams.end()) {
            const auto other=seam->a==e?seam->b:seam->a;
            const auto [c,d]=ends(pattern,other);
            ImGui::TextWrapped("To %s / %u   %.1f cm",pattern.panels[other.panel].name.c_str(),other.corner+1,double(glm::length(c-d)*100));
            if (ImGui::SmallButton("Flip seam")) {remember();seam->reverse=!seam->reverse;commit(true);return;}
            same();
            if (ImGui::SmallButton("Unpick seam")) {remember();unpick(pattern,e);commit(true);return;}
        }
    }
    auto& panel=pattern.panels[piece_];
    if (pattern.slot>=3 && ImGui::SmallButton("Frame selected piece")) {
        V3 lo(10),hi(-10);
        for (Id i=0;i<sim.sheet().points.size();++i) if (sim.sheet().points[i].panel==piece_) {
            lo=glm::min(lo,sim.sheet().positions[i]);hi=glm::max(hi,sim.sheet().positions[i]);
        }
        focus_=(lo+hi)*.5f;
        scale_=std::clamp(.59f*sim.body().height/std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z,.1f}),1.f,7.f);
    }
    if (pattern.slot==3 || pattern.slot==4) {
        bool formed=pattern.formed;
        if (ImGui::Checkbox("Hold shape",&formed)) {
            remember();pattern.formed=formed;
            commit(true);return;
        }
        ImGui::SetItemTooltip("Keep the form under gravity and skin it to the rig. Turn off to drape loose fabric.");
        if (pattern.slot==3 && formed) {
            constexpr std::array labels{"Automatic","Left upper","Right upper","Left sole","Right sole"};
            const int current=panel.leg?(panel.sole?3:1)+(sim.body().left_sign*panel.leg<0):0;
            studio::property("Attachment");
            if (ImGui::BeginCombo("##side",labels[current])) {
                for (int i=0;i<int(labels.size());++i) if (ImGui::Selectable(labels[i],i==current)) {
                    remember();
                    if (!i || panel.sole!=(i>=3)) panel.forepart=0;
                    panel.sole=i>=3;
                    panel.leg=i?int(sim.body().left_sign)*(i%2?1:-1):0;
                    commit(true);
                    ImGui::EndCombo();
                    return;
                }
                ImGui::EndCombo();
            }
            if (panel.leg && panel.guides.size()>=(panel.sole?4u:5u)) {
                int side=panel.forepart+1;
                studio::property("Toe quarter");
                if (ImGui::Combo("##quarter",&side,"Front -X\0Rear / other\0Front +X\0")) {
                    remember();panel.forepart=side-1;refresh_atlas_=true;commit(false);return;
                }
                ImGui::SetItemTooltip("Choose both sides on each foot. Front quarters run from the side to the centre toe seam.");
            }
        }
    }
    const auto edit_together=[&](Id i) {
        if (all_fabric_ || piece_==i) return true;
        const auto& other=pattern.panels[i];
        return match_material_ && pattern.slot==3 && panel.leg && other.leg && panel.sole==other.sole;
    };
    if (studio::section("Fabric")) {
        ImGui::Checkbox("Edit all panels",&all_fabric_);
        if (pattern.slot==3 && !all_fabric_)
            ImGui::Checkbox(panel.sole?"Both soles":"Both uppers",&match_material_);
        const auto apply=[&](auto edit) {
            remember();
            refresh_atlas_=true;
            for (Id i=0;i<pattern.panels.size();++i)
                if (edit_together(i)) edit(pattern.panels[i].fabric);
        };
        studio::property("Preset");
        if (ImGui::BeginCombo("##fabric","Choose fabric...")) {
            for (Id i=0;i<fabrics.size();++i) if (ImGui::Selectable(fabrics[i])) {
                apply([i](Fabric& f){set_fabric(f,i);});commit(false);play=true;
            }
            ImGui::EndCombo();
        }
        auto& f=panel.fabric;
        auto color=f.color;
        studio::property("Tint");
        if (ImGui::ColorEdit3("##Tint",&color.x,ImGuiColorEditFlags_NoInputs|ImGuiColorEditFlags_NoLabel))
            apply([&](Fabric& mat){mat.color=color;});
        if (ImGui::IsItemDeactivatedAfterEdit()) commit(false);
        same();
        if (ImGui::SmallButton("Import image...")) {
            try {
                const auto file=file_dialog(false,true);
                if (!file.empty()) {
                    auto temp=f;
                    import_print(temp,file);
                    apply([&](Fabric& mat){mat.print=temp.print;mat.weave=5;mat.color=V3(1);});
                    commit(false);
                }
            } catch (const std::exception& e) {abort(e.what());return;}
        }
        studio::property("Texture");
        if (ImGui::BeginCombo("##weave",weaves[f.weave])) {
            for (Id i=0;i<weaves.size();++i) {
                if (i==5 && (f.print.empty() || all_fabric_)) continue;
                if (ImGui::Selectable(weaves[i],f.weave==i)) {
                    apply([i](Fabric& mat){mat.weave=i;});commit(false);
                }
            }
            ImGui::EndCombo();
        }
        const auto slider=[&](const char* label,float Fabric::*member,float lo,float hi,float units=1.f,const char* format="%.2f") {
            float v=(f.*member)*units;
            const auto edit=studio::parameter(label,&v,lo,hi,format);
            if (edit.changed) apply([&](Fabric& mat){mat.*member=v/units;});
            if (edit.finished) {commit(false); if (member!=&Fabric::repeat && member!=&Fabric::roughness) play=true;}
        };
        slider("Repeat cm",&Fabric::repeat,1,150,100,"%.1f");
        slider("Roughness",&Fabric::roughness,.1f,1);
        slider("Thickness mm",&Fabric::thickness,.2f,15,1000,"%.1f");
        slider("Mass g/m2",&Fabric::density,20,1200,1,"%.0f");
        slider("Width ease %",&Fabric::ease,-25,40,100,"%.1f");
        ImGui::SetItemTooltip("Adjust relaxed width across the grain. Negative values give a closer fit without shortening the panel.");
        slider("Length ease %",&Fabric::length_ease,-25,40,100,"%.1f");
        ImGui::SetItemTooltip("Extra length along the grain gives the cloth room to fold at a bend or gather above a cuff.");
        slider("Warp stretch",&Fabric::stretch,0,1);
        bool linked=f.weft<0;
        if (ImGui::Checkbox("Match weft to warp",&linked)) {
            apply([&](Fabric& mat){mat.weft=linked?-1.f:mat.stretch;});commit(false);play=true;
        }
        if (!linked) slider("Weft stretch",&Fabric::weft,0,1);
        slider("Bend stiffness",&Fabric::bend,0,1);
        slider("Crease retention",&Fabric::crease,0,1);
        ImGui::SetItemTooltip("How much of a bend the cloth retains after compression. High values encourage deeper, longer lasting folds.");
        slider("Spring back",&Fabric::recovery,0,1);
        slider("Damping",&Fabric::damping,0,1);
        if (ImGui::TreeNodeEx("Lining & insulation",f.lined()?ImGuiTreeNodeFlags_DefaultOpen:0)) {
            slider("Lining mm",&Fabric::lining,0,12,1000,"%.1f");
            slider("Fill mm",&Fabric::fill,0,80,1000,"%.1f");
            if (f.lined()) {
                auto lining=f.lining_color;
                if (ImGui::ColorEdit3("Inside tint",&lining.x,ImGuiColorEditFlags_NoInputs))
                    apply([&](Fabric& mat){mat.lining_color=lining;});
                if (ImGui::IsItemDeactivatedAfterEdit()) commit(false);
            }
            if (f.fill>0) {
                slider("Compressibility",&Fabric::softness,0,1);
                bool quilt=f.quilt>0;
                if (ImGui::Checkbox("Quilt channels",&quilt)) {
                    apply([&](Fabric& mat){mat.quilt=quilt?.125f:0.f;});commit(false);play=true;
                }
                if (quilt) slider("Pitch cm",&Fabric::quilt,2.1f,60,100,"%.1f");
            }
            ImGui::TextDisabled("Relaxed %.1f mm    %.0f g/m2",1000*(f.thickness+f.lining+f.fill),f.mass());
            ImGui::TreePop();
        }
    }
    if (studio::section("Binding & stitches",false)) {
        const auto decorate=[&](auto edit) {
            remember();
            refresh_atlas_=true;
            for (Id i=0;i<pattern.panels.size();++i)
                if (edit_together(i)) edit(pattern.panels[i]);
        };
        float width=panel.binding*1000;
        const auto edge=studio::parameter("Binding mm",&width,0,60,"%.1f");
        if (edge.changed) decorate([&](Panel& piece){piece.binding=width*.001f;});
        if (edge.finished) commit(false);
        if (!panel.guides.empty()) {
            float fringe=1000*panel.fringe;
            const auto ends=studio::parameter("Fringe mm",&fringe,0,125,"%.0f");
            if (ends.changed) {
                decorate([&](Panel& piece){if (!piece.guides.empty()) piece.fringe=fringe*.001f;});
                refresh_details_=true;
            }
            if (ends.finished) commit(false);
        }
        studio::property("Thread");
        auto thread=panel.thread;
        if (ImGui::ColorEdit3("##Thread",&thread.x,ImGuiColorEditFlags_NoInputs|ImGuiColorEditFlags_NoLabel))
            decorate([&](Panel& piece){piece.thread=thread;});
        if (ImGui::IsItemDeactivatedAfterEdit()) commit(false);
        same();
        bool seams=panel.topstitch;
        if (ImGui::Checkbox("Topstitch seams",&seams)) {
            decorate([&](Panel& piece){piece.topstitch=seams;});commit(false);
        }
        studio::property("Details");
        const auto label=[&](Id i){return i==9?(panel.hand?"Glove leather":"Shoe leather"):finishes[i];};
        if (ImGui::BeginCombo("##details",label(panel.finish))) {
            for (Id i=0;i<finishes.size();++i) if (ImGui::Selectable(label(i),i==panel.finish)) {
                decorate([i](Panel& piece){piece.finish=i;});commit(false);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Surface stitching, hardware and pocket outlines in the fabric atlas.");
    }
    if (studio::section("Volume & cut")) {
        if (!panel.guides.empty()) {
            bool smooth=panel.curved,pressed=panel.pressed;
            if (ImGui::Checkbox("Smooth guides",&smooth) ||
                    (!pattern.formed && ImGui::Checkbox("Set folds from guides",&pressed))) {
                remember();
                for (Id i=0;i<pattern.panels.size();++i) if (edit_together(i) && !pattern.panels[i].guides.empty()) {
                    pattern.panels[i].curved=smooth;
                    pattern.panels[i].pressed=pressed;
                }
                commit(true,false);return;
            }
        }
        const auto change=studio::parameter(panel.sector>0?"Skirt sweep":"Hem width",&flare_,.5f,2.f,"%.2fx");
        if (change.finished) {
            remember();
            try {
                for (Id i=0;i<pattern.panels.size();++i)
                    if (i==piece_ || (panel.sector>0 && pattern.panels[i].sector>0) ||
                        (all_fabric_ && pattern.panels[i].hoop>0)) flare(pattern.panels[i],flare_);
                flare_=1;
                commit(true,false);
            } catch (const std::exception& e){abort(e.what());}
            return;
        }
        float radius=panel.hoop*100;
        const auto edit=studio::parameter("Hoop cm",&radius,0,100,"%.1f");
        if (edit.changed) {
            remember();
            const auto prior=change_->pattern.panels[piece_].hoop;
            for (Id i=0;i<pattern.panels.size();++i)
                if (i==piece_ || (panel.sector>0 && pattern.panels[i].sector>0) ||
                    (prior>0 && change_->pattern.panels[i].hoop==prior))
                    pattern.panels[i].hoop=radius/100;
            play=true;
        }
        if (edit.finished) commit(false);
        ImGui::TextDisabled("Hoop 0 = no petticoat");
        if (panel.sector>0) {
            studio::property("Gathers");
            int folds=int(panel.gathers);
            if (ImGui::SliderInt("##gathers",&folds,0,18)) {
                remember();
                for (auto& piece:pattern.panels)
                    if (piece.sector>0) piece.gathers=Id(folds);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {commit(true,false);return;}
        }
        bool skirt=panel.skirt_skin;
        if (ImGui::Checkbox("Skirt skin weights",&skirt)) {
            remember();
            for (Id i=0;i<pattern.panels.size();++i)
                if (i==piece_ || (panel.sector>0 && pattern.panels[i].sector>0)) pattern.panels[i].skirt_skin=skirt;
            commit(false);
        }
        ImGui::SetItemTooltip("Blend the hips and both thighs under a loose hem when baking.");
        if (skirt && !sim.body().soma) {
            bool arms=pattern.arm_space;
            if (ImGui::Checkbox("Make room for arms",&arms)) {remember();pattern.arm_space=arms;commit(false);}
            ImGui::SetItemTooltip("Adjust arm spread for the generated template idle, walk and run.");
        }
    }
    if (pattern.formed && !panel.hand && panel.guides.empty() && ImGui::Button("Add shape sections")) {
        remember();
        V2 lo(4),hi(-4);
        for (auto q:panel.rings.front()) {lo=glm::min(lo,q);hi=glm::max(hi,q);}
        for (int j=0;j<5;++j) {
            auto& g=panel.guides.emplace_back();
            g.y=glm::mix(hi.y,lo.y,.25f*j);
            g.left=lo.x;g.right=hi.x;
            for (Id i=0;i<5;++i) g.arc[i]={glm::mix(lo.x,hi.x,.25f*i),g.y,0};
        }
        panel.wrap=0;
        commit(true,false);
        return;
    }
    if (pattern.formed && !panel.guides.empty() && studio::section("Shape sections",false)) {
        station_=std::clamp(station_,0,int(panel.guides.size())-1);
        studio::property("Section");
        ImGui::SliderInt("##row",&station_,0,int(panel.guides.size())-1);
        ImGui::TextWrapped("Edit the five guide points in local XYZ millimetres. Shared edges meet at their average.");
        auto& row=panel.guides[station_];
        for (Id i=0;i<row.arc.size();++i) {
            ImGui::PushID(int(i));
            auto xyz=row.arc[i]*1000.f;
            studio::property(("Point "+std::to_string(i+1)).c_str());
            if (ImGui::DragFloat3("##location",&xyz.x,.25f,-3999,3999,"%.1f",ImGuiSliderFlags_AlwaysClamp)) {
                remember();
                row.arc[i]=xyz*.001f;
            }
            const bool changed=ImGui::IsItemDeactivatedAfterEdit();
            ImGui::PopID();
            if (changed) {commit(true,false);return;}
        }
    }
    if (studio::section("Placement",false)) {
        auto v=panel.origin*100.f;
        studio::property("XYZ cm");
        if (ImGui::DragFloat3("##origin",&v.x,.3f,-350,350,"%.1f",ImGuiSliderFlags_AlwaysClamp)) {
            remember();panel.origin=v*.01f;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {commit(true,false);return;}
        const auto param=[&](const char* label,float& field,float lo,float hi) {
            auto value=field;
            auto edit=studio::parameter(label,&value,lo,hi);
            if (edit.changed) {remember();field=value;}
            if (edit.finished) {commit(true,false);return true;}
            return false;
        };
        if (param("Yaw degrees",panel.yaw,-180,180)) return;
        float wrap=panel.wrap*100;
        auto edit=studio::parameter("Wrap cm",&wrap,0,95,"%.1f");
        if (edit.changed) {remember();panel.wrap=wrap<1.51f?0:wrap/100;}
        if (edit.finished) {commit(true,false);return;}
        auto back=panel.back;
        if (ImGui::Checkbox("Back facing",&back)) {remember();panel.back=back;commit(true,false);return;}
    }
    if (studio::section("Fitting")) {
        float mm=pattern.spacing*1000;
        const auto edit=studio::parameter("Spacing mm",&mm,10,65, "%.1f");
        if (edit.changed) {remember();pattern.spacing=mm/1000;}
        if (edit.finished) {commit(true);return;}
        studio::parameter("Gravity",&sim.gravity,0,2);
        float cm=brush_*100;
        if (studio::parameter("Pull radius cm",&cm,1,30,"%.1f").changed) brush_=cm*.01f;
        ImGui::Checkbox("Self contact",&sim.self_contact);
        if (ImGui::Button("Release all pins")) {
            remember(); pattern.pins.clear();commit(false);play=true;
        }
        if (compact_) {
            if (ImGui::Checkbox("Strain map",&strain_) && strain_) thickness_map_=false;
            same();ImGui::Checkbox("Wireframe",&wire_);
        }
    }
}
} // namespace nane

namespace nane {
namespace {
void triangle(ImDrawList& d,V2 a,V2 b,V2 c,ImU32 ca,ImU32 cb,ImU32 cc) {
    const auto uv=ImGui::GetFontTexUvWhitePixel();
    d.PrimReserve(3,3);
    d.PrimVtx(screen(a),uv,ca);
    d.PrimVtx(screen(b),uv,cb);
    d.PrimVtx(screen(c),uv,cc);
}
void textured(ImDrawList& d,V2 a,V2 b,V2 c,ImU32 ca,ImU32 cb,ImU32 cc,V2 ua,V2 ub,V2 uc) {
    d.PrimReserve(3,3);
    d.PrimVtx(screen(a),screen(ua),ca);
    d.PrimVtx(screen(b),screen(ub),cb);
    d.PrimVtx(screen(c),screen(uc),cc);
}
V2 closest(V2 p,V2 a,V2 b) {
    const auto v=b-a;
    return a+v*std::clamp(glm::dot(p-a,v)/std::max(.00001f,glm::dot(v,v)),0.f,1.f);
}
float depth_range(const Pattern& pattern) {
    float depth=.0001f;
    for (const auto& panel:pattern.panels) {
        const auto& f=panel.fabric;
        depth=std::max(depth,f.thickness+f.lining+f.fill);
    }
    return depth;
}
V3 depth_color(float value) {
    const V3 low{.19f,.36f,.92f},mid{.08f,.93f,.82f},high{1.f,.76f,.24f};
    return value<.5f?glm::mix(low,mid,2*value):glm::mix(mid,high,std::min(1.f,2*value-1.f));
}
V3 strain_color(float extension) {
    return extension<.08f?glm::mix(V3{.12f,.52f,.56f},V3{.99f,.76f,.24f},extension/.08f):
        glm::mix(V3{.99f,.76f,.24f},V3{.98f,.14f,.13f},std::min(1.f,(extension-.08f)/.16f));
}
}
void StudioTailoring::board(ImVec2 size) {
    ImGui::InvisibleButton("##cutting-table",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered=ImGui::IsItemHovered();
    const auto tl=point(ImGui::GetItemRectMin()),br=point(ImGui::GetItemRectMax());
    auto& d=*ImGui::GetWindowDrawList();
    d.PushClipRect(screen(tl),screen(br),true);
    d.AddRectFilled(screen(tl),screen(br),paper);
    const auto& io=ImGui::GetIO();
    const auto mouse=point(io.MousePos), center=(tl+br)*.5f;
    if (hovered) {
        if (io.MouseWheel!=0) {
            const auto z=std::clamp(zoom_*std::pow(1.14f,io.MouseWheel),.3f,10.f);
            pan_+=(mouse-center-pan_)*(1-z/zoom_);
            zoom_=z;
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) pan_+=point(io.MouseDelta);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Middle)) {pan_={};zoom_=1;}
    }
    const auto count=Id(pattern.panels.size());
    if (layout_.size()!=count) {
        layout_.resize(count);
        for (Id i=0;i<count;++i) {
            auto& bounds=layout_[i];
            bounds.lo=V2(4);bounds.hi=V2(-4);
            for (auto v:pattern.panels[i].rings.front()) {
                bounds.lo=glm::min(bounds.lo,v);bounds.hi=glm::max(bounds.hi,v);
            }
        }
    }
    const auto shown=[&](Id i){return !single_ || i==piece_;};
    // Pack in reading order, keeping a common scale even for wide skirts
    // next to small bodice and belt pieces. Reserve space for the labels.
    std::array<float,max_panels> widths{},heights{},offsets{};
    std::array<Id,max_panels> rows{};
    const auto pack=[&](float s) {
        widths.fill(0);heights.fill(0);
        Id row=0;
        for (Id i=0;i<count;++i) if (shown(i)) {
            const auto extent=(layout_[i].hi-layout_[i].lo)*s;
            const float width=std::max(extent.x,110.f)+26.f;
            if (width>size.x-12) return size.y+1;
            if (widths[row]>0 && widths[row]+width>size.x-12) ++row;
            rows[i]=row;
            offsets[i]=widths[row]+width*.5f;
            widths[row]+=width;
            heights[row]=std::max(heights[row],extent.y+48.f);
        }
        float h=0;
        for (auto v:heights) h+=v;
        return h;
    };
    float low=.1f,high=10000.f;
    for (int pass=0;pass<20;++pass) {
        const auto mid=(low+high)*.5f;
        if (pack(mid)<=size.y-58) low=mid; else high=mid;
    }
    const float total=pack(low);
    const float scale=zoom_*low;
    const V2 axes{scale,-scale};
    for (Id i=0;i<count;++i) if (shown(i)) {
        const auto row=rows[i];
        float y=heights[row]*.5f-total*.5f+8.f;
        for (Id j=0;j<row;++j) y+=heights[j];
        auto& layout=layout_[i];
        layout.offset=center+pan_+zoom_*V2{offsets[i]-widths[row]*.5f,y}
            -(layout.lo+layout.hi)*.5f*axes;
    }
    const auto project=[&](Id i,V2 local){return layout_[i].offset+axes*local;};
    const auto cursor=[&](Id i){
        auto local=(mouse-layout_[i].offset)/axes;
        if (snap_ && !io.KeyAlt) local=glm::round(local*200.f)/200.f;
        return local;
    };
    float step=.05f;
    while (step*scale<18) step*=2;
    while (step*scale>68) step*=.5f;
    if (show_grid_) {
        const float spacing=scale*step;
        const auto first=tl+glm::mod(layout_[piece_].offset-tl,V2(spacing));
        for (float x=first.x;x<br.x;x+=spacing) d.AddLine({x,tl.y},{x,br.y},grid);
        for (float y=first.y;y<br.y;y+=spacing) d.AddLine({tl.x,y},{br.x,y},grid);
    }
    const auto& sheet=sim.sheet();
    const float range=thickness_map_?depth_range(pattern):1.f;
    const bool texture=atlas_ && !refresh_atlas_ && !strain_ && !wire_ && !thickness_map_ && uv_.size()==sheet.points.size();
    if (texture) d.PushTexture(atlas_);
    if (!moving_) for (auto t:sheet.faces) {
        const Id i=sheet.points[t[0]].panel;
        if (!shown(i)) continue;
        const auto px=[&](Id k){return project(i,sheet.points[k].local);};
        if (texture) {
            const auto tint=rgb(V3(i==piece_?1.f:.76f));
            textured(d,px(t[0]),px(t[1]),px(t[2]),tint,tint,tint,uv_[t[0]],uv_[t[1]],uv_[t[2]]);
            continue;
        }
        const auto color=[&](Id k){
            const auto& f=pattern.panels[i].fabric;
            auto c=thickness_map_?depth_color(sim.shell().fitted_depth(sheet,k)/range):
                strain_?strain_color(sim.strain()[k]):swatch(f,sheet.points[k].local);
            return rgb(c*(i==piece_?.76f:.47f)+V3(.05f));
        };
        triangle(d,px(t[0]),px(t[1]),px(t[2]),color(t[0]),color(t[1]),color(t[2]));
        if (wire_) for (Id k=0;k<3;++k)
            d.AddLine(screen(px(t[k])),screen(px(t[(k+1)%3])),IM_COL32(16,24,31,70));
    }
    if (texture) d.PopTexture();
    std::optional<Edge> corner,edge;
    Id under=piece_;
    float dv=9, de=10;
    const auto endpoints=[&](Edge e){auto [a,b]=ends(pattern,e);return std::array{project(e.panel,a),project(e.panel,b)};};
    for (Id i=0;i<count;++i) if (shown(i)) {
        const auto& piece=pattern.panels[i];
        const auto& box=layout_[i];
        auto pos=project(i,{box.lo.x,box.hi.y});
        if (glm::all(glm::greaterThanEqual(mouse,pos)) && glm::all(glm::lessThanEqual(mouse,project(i,{box.hi.x,box.lo.y})))) under=i;
        d.AddText(screen(pos-V2(0,22)),i==piece_?cyan:ink,piece.name.c_str());
        for (Id j=0;j<piece.rings.size();++j) for (Id k=0;k<piece.rings[j].size();++k) {
            const Edge e{i,j,k};
            const auto [a,b]=endpoints(e);
            const auto dist=glm::length(mouse-a),seg=glm::length(closest(mouse,a,b)-mouse);
            if (dist<dv) {dv=dist;corner=e;}
            if (seg<de) {de=seg;edge=e;}
            d.AddLine(screen(a),screen(b),i==piece_?cyan:dim,i==piece_?2.f:1.3f);
        }
    }
    constexpr std::array thread{IM_COL32(236,177,97,255),IM_COL32(161,150,246,255),
        IM_COL32(105,203,160,255),IM_COL32(240,130,137,255)};
    for (Id i=0;i<pattern.seams.size();++i) {
        const auto& s=pattern.seams[i];
        const auto col=thread[i%thread.size()];
        const auto [a,b]=endpoints(s.a);
        const auto [c,e]=endpoints(s.b);
        const bool hot=selected_==s.a || selected_==s.b || (hovered && (edge==s.a || edge==s.b));
        if (hot && !single_) {
            d.AddLine(screen(a),screen(s.reverse?e:c),col);
            d.AddLine(screen(b),screen(s.reverse?c:e),col);
        }
        for (auto side:{s.a,s.b}) if (shown(side.panel)) {
            auto [u,v]=endpoints(side);
            if (side==s.b && s.reverse) std::swap(u,v);
            d.AddLine(screen(u),screen(v),col,hot?4.f:2.5f);
            if (glm::length(v-u)>18.f) {
                const auto mid=.5f*(u+v), dir=glm::normalize(v-u);
                const V2 normal{-dir.y,dir.x};
                d.AddTriangleFilled(screen(mid+5.f*dir),screen(mid-5.f*dir-4.f*normal),screen(mid-5.f*dir+4.f*normal),col);
            }
        }
    }
    for (Id i=0;i<count;++i) if (shown(i)) {
        const auto& panel=pattern.panels[i];
        for (Id j=0;j<panel.rings.size();++j) for (Id k=0;k<panel.rings[j].size();++k) {
            const Edge e{i,j,k};
            const auto pos=screen(project(i,panel.rings[j][k]));
            const bool hot=selected_==e || (hovered && corner==e);
            d.AddCircleFilled(pos,hot?5.5f:3.8f,paper);
            d.AddCircle(pos,hot?5.f:3.3f,hot?gold:ink,12,1.5f);
        }
    }
    if (pending_ && shown(pending_->panel)) {
        const auto [a,b]=endpoints(*pending_);
        d.AddLine(screen(a),screen(b),gold,4);
        d.AddLine(screen(.5f*(a+b)),io.MousePos,gold);
    }
    if (hovered && edge) {
        const auto [a,b]=endpoints(*edge);
        d.AddLine(screen(a),screen(b),ink,2);
        char label[40];std::snprintf(label,sizeof(label),"%.1f cm",100.f*glm::length(b-a)/scale);
        d.AddText(screen(mouse+V2(12,-19)),gold,label);
    }
    if (hovered) {
        constexpr std::array instructions{
            "Drag a corner. Select an edge for details. Alt ignores snapping.",
            "Click an edge to add a point. Splitting a sewn edge opens that seam.",
            "Drag inside a panel for an oval cutout. Edit its points to reshape it.",
            "Drag from an edge into the cloth. Select Edit to adjust each lip.",
            "Select two edges. The arrows show which ends join. Escape clears the first edge.",
            "Click a coloured edge to undo its seam."};
        hint_=instructions[int(tool_)];
        hint_+="     Wheel   Zoom     Middle drag   Pan";
    }
    try {
        if (hovered && ImGui::IsMouseClicked(0)) {
            if (tool_==Tool::move) {
                select(corner?corner->panel:edge?edge->panel:under);
                selected_=corner?corner:edge;
                moving_=corner;
            } else if (tool_==Tool::cutout) {
                select(under);cut_start_=cursor(piece_);
            } else if (edge) {
                const auto e=*edge;
                const auto [a,b]=ends(pattern,e);
                const auto pos=closest(cursor(e.panel),a,b);
                edge_action(e,pos,false);
            } else if (tool_==Tool::sew) pending_.reset();
        }
        if (moving_) {
            const auto e=*moving_;
            if (ImGui::IsMouseDragging(0,2)) {
                remember();
                pattern.panels[e.panel].rings[e.ring][e.corner]=cursor(e.panel);
            }
            if (!ImGui::IsMouseDown(0)) {moving_.reset();commit(true);}
        }
        if (cut_start_ && !cut_active_) {
            const auto a=*cut_start_,b=cursor(piece_);
            const auto offset=.5f*(a+b),radius=.5f*glm::abs(b-a);
            if (tool_==Tool::cutout) {
                std::array<V2,12> hole{};
                for (Id i=0;i<12;++i) {
                    const float theta=.52359878f*float(i);
                    hole[i]=offset+radius*V2{std::cos(theta),std::sin(theta)};
                }
                for (Id i=0;i<12;++i)
                    d.AddLine(screen(project(piece_,hole[i])),screen(project(piece_,hole[(i+1)%12])),gold,2);
            } else d.AddLine(screen(project(piece_,a)),screen(project(piece_,b)),gold,2);
            if (!ImGui::IsMouseDown(0)) end_cut(b);
        }
    } catch (const std::exception& e) {abort(e.what());}
    d.AddText(screen(tl+V2(12,9)),ink,"2D   /   PATTERN");
    char label[40];std::snprintf(label,sizeof(label),"%.2g cm",100*step);
    d.AddLine({tl.x+14,br.y-18},{tl.x+14+step*scale,br.y-18},dim,2);
    d.AddText({tl.x+24+step*scale,br.y-26},dim,label);
    d.PopClipRect();
}
} // namespace nane

namespace nane {
void StudioTailoring::edge_action(Edge edge,V2 pos,bool in_3d) {
    if (tool_==Tool::slit) {
        select(edge.panel);
        selected_=edge;
        cut_start_=pos;
        cut_active_=in_3d;
        return;
    }
    if (tool_==Tool::sew && !pending_) {pending_=edge;return;}
    remember();
    if (tool_==Tool::insert) insert_corner(pattern,edge,pos);
    else if (tool_==Tool::unpick) unpick(pattern,edge);
    else if (tool_==Tool::sew) sew(pattern,*pending_,edge,reverse_);
    select(edge.panel);
    if (tool_==Tool::sew) selected_=edge;
    commit(true);
}

void StudioTailoring::end_cut(V2 end) {
    const auto start=*cut_start_;
    cut_start_.reset();
    cut_active_=false;
    remember();
    if (tool_==Tool::cutout) {
        const auto center=.5f*(start+end),r=.5f*glm::abs(end-start);
        auto& ring=pattern.panels[piece_].rings.emplace_back();
        for (Id i=0;i<12;++i) {
            const auto theta=.52359878f*float(i);
            ring.push_back(center+r*V2{std::cos(theta),std::sin(theta)});
        }
    } else if (selected_) slash(pattern,*selected_,start,end,opening_);
    commit(true);
}

void StudioTailoring::surface_tools(ImDrawList& d,std::optional<Id> under,V2 hit,float scale) {
    const auto& sheet=sim.sheet();
    const auto& io=ImGui::GetIO();
    const auto active=under?sheet.points[*under].panel:piece_;
    const auto& piece=pattern.panels[active];
    std::optional<Edge> edge;
    V2 touch{};
    float distance=std::clamp(10.f/scale,.004f,.041f);
    if (under && tool_!=Tool::cutout) {
        // Use the hit triangle's material coordinates so a fold or the
        // hidden side of a garment cannot steal a cut on the front.
        for (Id r=0;r<piece.rings.size();++r) for (Id k=0;k<piece.rings[r].size();++k) {
            const Edge candidate{active,r,k};
            const auto [a,b]=ends(pattern,candidate);
            const auto q=closest(hit,a,b);
            if (glm::length(q-hit)<distance) {
                edge=candidate;
                distance=glm::length(q-hit);
                touch=q;
            }
        }
    }
    const auto locate=[&](Id panel,V2 p)->std::optional<V2> {
        for (const auto& t:sheet.faces) {
            const auto& a=sheet.points[t[0]];
            if (a.panel!=panel) continue;
            const auto u=sheet.points[t[1]].local-a.local,v=sheet.points[t[2]].local-a.local;
            const auto q=p-a.local;
            const auto det=u.x*v.y-u.y*v.x;
            if (std::abs(det)<1.e-11f) continue;
            const auto x=(v.y*q.x-v.x*q.y)/det,y=(u.x*q.y-u.y*q.x)/det;
            if (x<-.0002f || y<-.0002f || x+y>1.0002f) continue;
            return fabric_[t[0]].p*(1-x-y)+fabric_[t[1]].p*x+fabric_[t[2]].p*y;
        }
        return {};
    };
    const auto mark=[&](Edge e,ImU32 color) {
        const auto [a,b]=ends(pattern,e);
        const auto samples=std::clamp(Id(glm::length(a-b)/pattern.spacing),2U,36U);
        auto prev=locate(e.panel,a);
        for (Id i=1;i<=samples;++i) {
            auto q=locate(e.panel,glm::mix(a,b,float(i)/float(samples)));
            if (prev && q) d.AddLine(screen(*prev),screen(*q),color,3.f);
            prev=q;
        }
    };
    if (edge) mark(*edge,cyan);
    if (pending_) mark(*pending_,gold);
    if (tool_==Tool::cutout) hint_="Drag across a panel to cut a hole. Refine the outline in Pattern.";
    else if (tool_==Tool::slit) hint_="Drag from just inside a highlighted edge towards the centre of the cloth.";
    else if (tool_==Tool::sew) hint_=pending_?"Choose the second edge. Escape clears the first.":"Pick the first edge of a seam.";
    else if (tool_==Tool::insert) hint_="Click near the edge to insert a pattern point. This opens the selected seam.";
    else hint_="Click near a sewn edge to open its seam.";
    if (ImGui::IsMouseClicked(0)) {
        if (under && tool_==Tool::cutout) {
            select(active);
            cut_start_=hit;
            cut_active_=true;
        } else if (edge) {
            edge_action(*edge,touch,true);
            if (!cut_start_) return;
        }
    }
    if (!cut_start_ || !cut_active_) return;
    const bool valid=under && active==piece_;
    const auto a=*cut_start_;
    if (valid && tool_==Tool::cutout) {
        const auto center=(a+hit)*.5f,r=glm::abs(a-hit)*.5f;
        auto prev=locate(piece_,center+V2(r.x,0));
        for (int i=1;i<=12;++i) {
            const auto angle=.52359878f*float(i);
            auto q=locate(piece_,center+r*V2{std::cos(angle),std::sin(angle)});
            if (prev && q) d.AddLine(screen(*prev),screen(*q),gold,2);
            prev=q;
        }
    } else if (auto pt=locate(piece_,a)) d.AddLine(screen(*pt),io.MousePos,valid?gold:dim,2);
    if (!ImGui::IsMouseDown(0)) {
        if (valid) end_cut(hit);
        else {cut_start_.reset();cut_active_=false;error="End the cut on the same pattern piece.";}
    }
}

// The fitting view draws inside the Studio GUI. Its pipeline has no depth
// attachment. Sorting by triangle centre lets a lower sleeve, pocket or
// patch of skin leak through at grazing angles. Resolve visibility at pixel
// centres, keep intact triangles and clip only partial ones into spans.
// The atlas stays resident, including while pulling or painting.
void StudioTailoring::draw_fit(ImDrawList& d,V2 tl,V2 br,bool atlas,bool texture,Id body_size) {
    if (br.x<=tl.x || br.y<=tl.y) return;
    const int left=int(std::floor(tl.x)),right=int(std::ceil(br.x)),width=right-left;
    const int top=int(std::floor(tl.y)),bottom=int(std::ceil(br.y));
    if (width<=0 || width>32768) return;
    // Bound scratch memory to 24 MiB even on a large desktop.
    const int strip=std::min(bottom-top,(3*1024*1024)/width);
    if (strip<=0) return;
    depth_.resize(std::size_t(strip)*width);
    const auto white=atlas?V2(.5f/1024.f,texel_):point(ImGui::GetFontTexUvWhitePixel());
    const auto uv=[&](const Face& f,Id i) {
        if (atlas) {
            if (f.cloth && texture) {
                const Id count=Id(active().shell().positions.size());
                if (i>=count) {
                    const auto q=details_.vertices[i-count].uv;
                    return V2(q.x,(1-q.y)*texel_*2048.f);
                }
                const auto source=active().shell().source[i];
                const bool inner=i>=uv_.size() && (i<2*uv_.size() ||
                    pattern.panels[active().sheet().points[source].panel].fabric.fill>0);
                return inner?lining_uv_[source]:uv_[source];
            }
            if (!f.cloth && i>=body_size && i-body_size<support_uv_.size()) return support_uv_[i-body_size];
        }
        return white;
    };
    const auto cross=[](V2 a,V2 b){return a.x*b.y-a.y*b.x;};
    for (int y0=top;y0<bottom;y0+=strip) {
        const auto y1=std::min(bottom,y0+strip);
        const auto row=[&](int y){return std::size_t(y-y0)*width;};
        std::fill_n(depth_.begin(),row(y1),Pixel{});
        for (Id k=0;k<faces_.size();++k) {
            auto& f=faces_[k];
            f.samples=f.visible=0;
            const auto& v=f.cloth?fabric_:mannequin_;
            const auto& a=v[f.t[0]];
            const auto& b=v[f.t[1]];
            const auto& c=v[f.t[2]];
            const auto u=b.p-a.p,w=c.p-a.p;
            const float inv=1.f/cross(u,w);
            const auto lo=glm::min(a.p,glm::min(b.p,c.p)),hi=glm::max(a.p,glm::max(b.p,c.p));
            const int xl=std::max(left,int(std::floor(lo.x))),xr=std::min(right,int(std::ceil(hi.x)));
            const int yl=std::max(y0,int(std::floor(lo.y))),yr=std::min(y1,int(std::ceil(hi.y)));
            for (int y=yl;y<yr;++y) {
                const float dy=y+.5f-a.p.y;
                for (int x=xl;x<xr;++x) {
                    const float dx=x+.5f-a.p.x;
                    const float s=(dx*w.y-dy*w.x)*inv,t=(dy*u.x-dx*u.y)*inv;
                    if (s<0 || t<0 || s+t>1) continue;
                    ++f.samples;
                    auto& pixel=depth_[row(y)+(x-left)];
                    const auto z=a.z+s*(b.z-a.z)+t*(c.z-a.z);
                    if (z<=pixel.z) continue;
                    if (pixel.face!=UINT32_MAX) --faces_[pixel.face].visible;
                    ++f.visible;
                    pixel={z,k};
                }
            }
        }
        d.PushClipRect({float(left),float(y0)},{float(right),float(y1)},true);
        if (atlas) d.PushTexture(atlas_);
        for (const auto& f:faces_) if (f.visible && f.visible==f.samples) {
            const auto& v=f.cloth?fabric_:mannequin_;
            const auto [i,j,k]=f.t;
            textured(d,v[i].p,v[j].p,v[k].p,v[i].color,v[j].color,v[k].color,uv(f,i),uv(f,j),uv(f,k));
        }
        for (int y=y0;y<y1;++y) {
            for (int x=0;x<width;) {
                const Id id=depth_[row(y)+x].face;
                const int start=x++;
                if (id==UINT32_MAX || faces_[id].visible==faces_[id].samples) continue;
                while (x<width && depth_[row(y)+x].face==id) ++x;
                const auto& f=faces_[id];
                const auto& v=f.cloth?fabric_:mannequin_;
                const auto [i,j,k]=f.t;
                const auto &a=v[i],&b=v[j],&c=v[k];
                const auto u=b.p-a.p,w=c.p-a.p;
                const auto inv=1.f/cross(u,w);
                const auto edge=[&](int offset) {
                    const auto p=V2(left+offset,y+.5f)-a.p;
                    const float s=cross(p,w)*inv,t=cross(u,p)*inv;
                    const auto channel=[&](int bit) {
                        const float base=float((a.color>>bit)&255);
                        return Id(std::clamp(base+s*(float((b.color>>bit)&255)-base)+
                                                   t*(float((c.color>>bit)&255)-base)+.5f,0.f,255.f))<<bit;
                    };
                    return std::pair{screen(uv(f,i)+s*(uv(f,j)-uv(f,i))+t*(uv(f,k)-uv(f,i))),
                                     channel(0)|channel(8)|channel(16)|channel(24)};
                };
                const auto [lu,lc]=edge(start);
                const auto [ru,rc]=edge(x);
                const float l=float(left+start),r=float(left+x),t=float(y);
                d.PrimReserve(6,4);
                const auto index=d._VtxCurrentIdx;
                for (unsigned n:{0U,1U,2U,0U,2U,3U}) d.PrimWriteIdx(ImDrawIdx(index+n));
                d.PrimWriteVtx({l,t},lu,lc);d.PrimWriteVtx({r,t},ru,rc);
                d.PrimWriteVtx({r,t+1},ru,rc);d.PrimWriteVtx({l,t+1},lu,lc);
            }
        }
        if (atlas) d.PopTexture();
        if (wire_) for (const auto& f:faces_) if (f.visible && f.cloth)
            d.AddTriangle(screen(fabric_[f.t[0]].p),screen(fabric_[f.t[1]].p),screen(fabric_[f.t[2]].p),IM_COL32(16,24,31,100));
        d.PopClipRect();
    }
}

void StudioTailoring::fitting(ImVec2 size) {
    ImGui::InvisibleButton("##dress-form",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight|
        ImGuiButtonFlags_MouseButtonMiddle);
    const auto& io=ImGui::GetIO();
    const bool hover=ImGui::IsItemHovered();
    const auto tl=point(ImGui::GetItemRectMin()),br=point(ImGui::GetItemRectMax());
    const auto mid=(tl+br)*.5f,mouse=point(io.MousePos);
    auto& d=*ImGui::GetWindowDrawList();
    d.PushClipRect(screen(tl),screen(br),true);
    d.AddRectFilledMultiColor(screen(tl),screen(br),IM_COL32(25,32,38,255),IM_COL32(25,32,38,255),
        IM_COL32(44,51,57,255),IM_COL32(44,51,57,255));
    const auto& fit=active();
    const auto& body=fit.body();
    const auto& support=fit.support();
    const auto& sheet=fit.sheet();
    const bool atlas=atlas_ && !refresh_atlas_ && uv_.size()==sheet.points.size();
    const bool analytical=heat_ || strain_ || thickness_map_;
    const bool texture=atlas && !analytical && !wire_;
    const float range=thickness_map_?depth_range(pattern):1.f;
    if (hover && !held_) {
        scale_=std::clamp(scale_*std::pow(1.14f,io.MouseWheel),.5f,7.f);
        if (ImGui::IsMouseDragging(1)) {
            angle_-=io.MouseDelta.x*.011f;
            pitch_=std::clamp(pitch_+io.MouseDelta.y*.011f,-1.48f,1.48f);
        }
        if (ImGui::IsMouseDoubleClicked(1)) {
            angle_=pitch_=0;
            scale_=.9f;focus_={0,body.height*.5f,0};
        }
    }
    const float scale=std::max(1.f,std::min((size.y-64.f)/body.height,(size.x-34.f)/(body.height*.79f))*scale_);
    const V3 right{std::cos(angle_),0,-std::sin(angle_)};
    const V3 eye{std::sin(angle_)*std::cos(pitch_),std::sin(pitch_),std::cos(angle_)*std::cos(pitch_)};
    const V3 up=glm::cross(eye,right);
    const auto world=[&](V2 v){return (right*v.x-up*v.y)/scale;};
    if (hover && ImGui::IsMouseDragging(2)) focus_-=world(point(io.MouseDelta));
    const auto screen_pos=[&](V3 p){
        const auto q=p-focus_;
        return mid+V2(glm::dot(q,right),-glm::dot(q,up))*scale;
    };
    const auto light=glm::normalize(-.45f*right+.78f*up+.72f*eye);
    const auto project=[&](V3 x,V3 n,V3 color) {
        const auto key=std::max(0.f,glm::dot(n,light));
        const auto edge=1.f-std::clamp(std::abs(glm::dot(n,eye)),0.f,1.f);
        const auto lit=color*(.28f+.70f*key)+edge*edge*V3(.06f,.08f,.095f);
        return Screen{screen_pos(x),glm::dot(x-focus_,eye),rgb(lit)};
    };
    mannequin_.clear();
    mannequin_.reserve(body.vertices.size()+support.vertices.size());
    for (const auto& v:body.vertices) mannequin_.push_back(project(v.p,v.normal,v.color));
    for (Id i=0;i<support.vertices.size();++i) {
        const auto& v=support.vertices[i];
        const bool under=atlas && i<support_uv_.size();
        mannequin_.push_back(project(v.p,v.normal,under?V3(1):v.color));
    }
    const auto support_base=Id(mannequin_.size());
    if (atlas) for (const auto& v:support_details_.vertices) {
        const auto x=deform(v.p,v.skin,fit.motion());
        const auto n=deform(v.n,v.skin,fit.motion(),0);
        mannequin_.push_back(project(x,n,V3(1)));
    }
    const auto& shell=fit.shell();
    const auto& details=detail_mesh();
    const Id first=Id(shell.positions.size());
    fabric_.resize(first+details.vertices.size());
    occlusion_.resize(sheet.points.size());
    if (!analytical) shell.occlusion(sheet,occlusion_);
    for (Id k=0;k<shell.positions.size();++k) {
        const auto i=shell.source[k];
        const auto& v=sheet.points[i];
        const auto& mat=pattern.panels[v.panel].fabric;
        const bool inner=k>=sheet.points.size() && (k<2*sheet.points.size() || mat.fill>0);
        const auto c=texture?V3(1):heat_?heat_color(i):strain_?strain_color(fit.strain()[i]):
            thickness_map_?depth_color(shell.displayed_depth(i)/range):
            inner && mat.lined()?mat.lining_color:swatch(mat,v.local);
        const float ao=analytical || inner?1.f:occlusion_[i].x;
        fabric_[k]=project(shell.positions[k],shell.normals[k],c*ao);
    }
    for (Id j=0;j<details.vertices.size();++j) {
        const auto& v=details.vertices[j];
        auto p=v.p,n=v.n;
        if (testing_) {
            if (v.surface==TrimSurface::fringe)
                p=shell.positions[v.source]+deform(p-sim.shell().positions[v.source],v.skin,fit.motion(),0);
            else p=deform(p,v.skin,fit.motion());
            n=deform(n,v.skin,fit.motion(),0);
            if (glm::dot(n,n)>1.e-12f) n=glm::normalize(n);
        }
        const auto& f=pattern.footwear;
        auto c=texture?V3(1):analytical?V3(.47f):
            v.surface==TrimSurface::cord?f.lace:v.surface==TrimSurface::brass?f.metal:
            v.surface==TrimSurface::rubber?f.rubber:pattern.panels[sheet.points[v.source].panel].fabric.color;
        if (texture && v.surface==TrimSurface::brass)
            c*=.76f+1.5f*std::pow(std::max(0.f,glm::dot(n,glm::normalize(light+eye))),14.f);
        fabric_[first+j]=project(p,n,c);
    }
    faces_.clear();
    faces_.reserve(body.faces.size()+shell.faces.size()+support.faces.size()+details.faces.size());
    float nearest=-1.e8f;
    std::optional<Id> under;
    V2 hit{};
    const auto cross=[](V2 a,V2 b){return a.x*b.y-a.y*b.x;};
    const auto add=[&](const auto& vertices,const auto& faces,bool cloth,Id offset=0) {
        for (auto t:faces) {
            for (auto& k:t) k+=offset;
            const auto &a=vertices[t[0]],&b=vertices[t[1]],&c=vertices[t[2]];
            const auto lo=glm::min(glm::min(a.p,b.p),c.p),hi=glm::max(glm::max(a.p,b.p),c.p);
            if (lo.x>br.x || lo.y>br.y || hi.x<tl.x || hi.y<tl.y) continue;
            const float area=cross(b.p-a.p,c.p-a.p);
            if (area>-.00001f) continue;
            faces_.push_back({t,cloth});
            if (hover && !held_ && mouse.x>=lo.x && mouse.y>=lo.y && mouse.x<=hi.x && mouse.y<=hi.y) {
                const float v=cross(mouse-a.p,c.p-a.p)/area,w=cross(b.p-a.p,mouse-a.p)/area;
                const float u=1-v-w, depth=a.z*u+b.z*v+c.z*w;
                if (u>=0 && v>=0 && w>=0 && depth>nearest) {
                    nearest=depth;
                    if (cloth) {
                        for (auto& j:t) j=j<first?shell.source[j]:details.vertices[j-first].source;
                        under=t[u>v?(u>w?0:2):(v>w?1:2)];
                        hit=sheet.points[t[0]].local*u+sheet.points[t[1]].local*v+sheet.points[t[2]].local*w;
                    }
                    else under.reset();
                }
            }
        }
    };
    add(mannequin_,body.faces,false);
    add(mannequin_,support.faces,false,Id(body.vertices.size()));
    if (atlas) add(mannequin_,support_details_.faces,false,support_base);
    add(fabric_,shell.faces,true);
    add(fabric_,details.faces,true,first);
    draw_fit(d,tl,br,atlas,texture,Id(body.vertices.size()));
    if (report_) for (const auto id:report_->intersections)
        d.AddCircle(screen(fabric_[id].p),3.6f,IM_COL32(255,98,204,240),10,1.5f);
    if (report_) for (const auto id:report_->folds)
        d.AddCircleFilled(screen(fabric_[id].p),2.2f,gold,8);
    if (report_) for (const auto id:report_->markers) {
        const auto at=screen(fabric_[id].p);
        d.AddCircleFilled(at,3.3f,IM_COL32(90,8,40,190),8);
        d.AddCircleFilled(at,2.1f,IM_COL32(255,68,81,255),8);
    }
    if (testing_) {
        if (heat_) {
            try {touch_weights(d,under,scale);} catch (const std::exception& e){abort(e.what());}
        } else if (hover) hint_="Right drag   Orbit     Middle drag   Pan     Wheel   Zoom     Escape   Back to fit";
    } else {
    for (auto i:sim.pinned()) {
        const auto pos=screen(fabric_[i].p);
        d.AddCircleFilled(pos,5,paper);
        d.AddCircleFilled(pos,3.5f,gold);
        if (hover && tool_==Tool::move && pin_mode_ && glm::length(mouse-fabric_[i].p)<7) under=i;
    }
    if (tool_!=Tool::move && (hover || (cut_start_ && cut_active_))) {
        try {surface_tools(d,under,hit,scale);}
        catch (const std::exception& e) {abort(e.what());}
    } else if (hover || held_) hint_=pin_mode_?
        "Click the cloth to pin it. Click a gold pin to release it.":
        "Left drag   Pull cloth     Wheel while pulling   Depth     Shift on release   Pin     Right drag   Orbit     Middle drag   Pan";
    if (tool_==Tool::move && under && !held_) {
        d.AddCircle(screen(fabric_[*under].p),pin_mode_?7.f:brush_*scale,ink,32,1.4f);
        if (ImGui::IsMouseClicked(0)) {
            const auto index=*under;
            select(sheet.points[index].panel);
            if (single_) layout_.clear();
            target_=sheet.positions[index];
            if (pin_mode_) set_pin(index,target_);
            else {
                remember();
                held_=index;
                resume_=play;
                sim.grab(index,target_,brush_);
            }
        }
    }
    if (held_) {
        if (ImGui::IsMouseDown(0)) {
            target_+=world(point(io.MouseDelta))+eye*io.MouseWheel*.015f;
            target_=glm::clamp(target_,V3(-3,-.2f,-3),V3(3,4,3));
            sim.grab(*held_,target_,brush_);
            d.AddLine(screen(fabric_[*held_].p),screen(screen_pos(target_)),gold,2);
            d.AddCircle(screen(screen_pos(target_)),scale*brush_,gold);
        } else {
            const Id i=*held_;
            held_.reset();
            sim.release();
            if (io.KeyShift) set_pin(i,sim.sheet().positions[i],false);
            else commit(false);
            play=resume_;
        }
    }
    }
    d.AddText(screen(tl+V2(12,9)),ink,testing_?(physical_?"3D   /   CLOTH PREVIEW":corrected()?"3D   /   BAKED POSES":"3D   /   SKIN PREVIEW"):"3D   /   FITTING");
    if (heat_) {
        d.AddText({tl.x+14,br.y-30},ink,sim.body().rig.bones[joint_].name.c_str());
    } else if (thickness_map_) {
        const float x=tl.x+14,y=br.y-30;
        d.AddRectFilled({x-6,y-8},{x+230,y+21},IM_COL32(16,23,31,222),4);
        d.AddText({x,y},ink,"0 mm");
        for (int i=0;i<2;++i) {
            const auto a=rgb(depth_color(.5f*i)),b=rgb(depth_color(.5f*(i+1)));
            d.AddRectFilledMultiColor({x+45+56*i,y+2},{x+101+56*i,y+11},a,b,b,a);
        }
        char label[96];
        std::snprintf(label,sizeof(label),"%.1f mm",range*1000);
        d.AddText({x+165,y},ink,label);
        if (under) {
            const float total=shell.displayed_depth(*under)*1000;
            const float fill=sheet.loft.empty()?0.f:total*sheet.loft[*under]/std::max(1.e-8f,shell.fitted_depth(sheet,*under));
            std::snprintf(label,sizeof(label),"%.2f mm   /   Textile %.2f   +   Fill %.2f",total,total-fill,fill);
            const auto width=ImGui::CalcTextSize(label).x;
            d.AddRectFilled({x-6,y-38},{x+width+7,y-11},IM_COL32(16,23,31,222),4);
            d.AddText({x,y-32},ink,label);
        }
    } else if (strain_) {
        d.AddText({tl.x+14,br.y-30},rgb(strain_color(0)),"Relaxed");
        d.AddText({tl.x+98,br.y-30},rgb(strain_color(.08f)),"8%");
        d.AddText({tl.x+150,br.y-30},rgb(strain_color(.24f)),"24%+");
    } else d.AddText({tl.x+14,br.y-30},dim,"RMB orbit     MMB pan     Wheel zoom");
    d.PopClipRect();
}
} // namespace nane
