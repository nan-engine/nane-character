#include "studio_tailoring.hpp"
#include "studio_widgets.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace nane {
using namespace tailoring;
namespace {
V3 ramp(float x) {
    constexpr std::array colors{V3(.046f,.074f,.21f),V3(.023f,.39f,.94f),V3(.032f,.83f,.58f),
                                V3(1,.81f,.088f),V3(1,.102f,.036f)};
    x=glm::clamp(x,0.f,1.f)*4;
    const auto k=std::min(3U,Id(x));
    return glm::mix(colors[k],colors[k+1],x-float(k));
}
bool match(std::string_view name,std::string_view part) {
    return part.empty() || std::search(name.begin(),name.end(),part.begin(),part.end(),
        [](unsigned char a,unsigned char b){return std::tolower(a)==std::tolower(b);})!=name.end();
}
}
const Skin& StudioTailoring::weights() {
    if (!manual_.empty()) return manual_;
    if (auto_.empty()) auto_=sim.bake(pattern).skin;
    return auto_;
}
void StudioTailoring::clip(const AnimationClip& source,float time) {
    // A Studio rebuild may replace the clip list while Tailor is open.
    // Keep only the sampled clip and bind its tracks to this mannequin.
    clip_=source;
    const auto& bones=sim.body().rig.bones;
    for (auto& track:clip_.tracks) {
        if (track.bone_index>=0 && Id(track.bone_index)<bones.size() &&
            (track.bone_name.empty() || bones[track.bone_index].name==track.bone_name)) continue;
        const auto it=std::ranges::find(bones,track.bone_name,&SkeletonBone::name);
        track.bone_index=it==bones.end()?-1:int(it-bones.begin());
    }
    std::erase_if(clip_.tracks,[](const auto& t){return t.bone_index<0;});
    if (clip_.tracks.empty() || !(clip_.duration_seconds>0)) clip_={};
    time_=clip_.name.empty()?0:wrap_clip_time(time,clip_.duration_seconds,clip_.looping);
}

void StudioTailoring::fit_mode() {
    report_.reset();
    if (!testing_) return;
    testing_=heat_=physical_=stroke_=false;
    layers_.clear();
    play=false;
    view_=saved_view_;
    focus_={0.f,sim.body().height*.5f,0.f};
    scale_=1;
    sampled_.reset();
    last_dab_.reset();
    pose_=0;
    spread_=0;
    blend_=1;
}
void StudioTailoring::retest(bool focus) {
    report_.reset();
    if (!testing_) return;
    const auto& body=sim.body();
    Garment g{pattern,sim.sheet(),weights(),manual()};
    const auto prepare=[&](std::span<const glm::mat4> motion) {
        preview_.pose(body,g,outfit,pose_,blend_,physical_,active_pattern_,motion,spread_);
        layers_.clear();
        if (!physical_) return;
        // Preserve the original offsets in the draw buffer even if the
        // outfit was authored in a different order. Jeans settle first.
        Id first=0;
        for (const auto& inner:outfit) if (below(inner.pattern.slot,pattern.slot)) {
            auto& layer=layers_.emplace_back();
            layer.first=first;
            first+=Id(inner.sheet.points.size());
            layer.fit.pose(body,inner,outfit,pose_,blend_,true,layer.cut,motion,spread_);
            preview_.update_layer(layer.fit,layer.first);
        }
        if (layers_.size()==2 && layers_.front().cut.slot==0) std::swap(layers_[0],layers_[1]);
    };
    if (pose_==clip_pose) {
        SkeletonPose sample;
        sample_animation_clip(body.rig,clip_,time_,false,sample);
        if (blend_<1) {
            SkeletonPose rest,blended;
            set_bind_pose(body.rig,rest);
            blend_poses(rest,sample,blend_,blended);
            sample=blended;
        }
        compute_skinning_matrices(body.rig,sample);
        prepare(sample.active_skin_matrices());
    } else prepare({});
    preview_.self_contact=sim.self_contact;
    preview_.gravity=sim.gravity;
    if (focus) {
        const auto& posed=preview_.body();
        float low=10,high=-10;
        for (const auto& v:posed.vertices) {low=std::min(low,v.p.y);high=std::max(high,v.p.y);}
        focus_={0,.5f*(low+high),pose_==1?.14f*blend_:0};
        scale_=std::clamp(.96f*body.height/std::max(.1f,high-low),.65f,1.48f);
        angle_=pose_==1?.92f:pose_==3?.64f:pose_==4?.86f:.22f;
        pitch_=pose_==1?.132f:.052f;
    }
    clock_=0;
    play=physical_;
}
void StudioTailoring::test_pose(Id pose,float blend,bool physical,bool heat,Id bone,std::optional<float> spread) {
    if (spread && !(*spread>=0 && *spread<=30)) throw std::runtime_error("Use 0 to 30 degrees of arm spread.");
    if (change_ || held_) throw std::runtime_error("Release the current tool first.");
    if (pose==clip_pose && clip_.name.empty()) throw std::runtime_error("Select an animation in Studio first.");
    if (pose>=poses.size() || bone>=sim.body().rig.bones.size() || !(blend>=0 && blend<=1))
        throw std::runtime_error("Invalid pose, blend or bone.");
    const bool focus=!testing_ || pose!=pose_;
    if (!testing_) {
        painter_.build(sim.sheet());
        saved_view_=view_;
        select(piece_);
        strain_=false;
        view_=2;
    }
    spread_=pose?spread.value_or(focus?0.f:spread_):0.f;
    pose_=pose;
    joint_=bone;
    blend_=blend;
    testing_=true;
    physical_=physical;
    heat_=heat;
    if (heat) strain_=thickness_map_=false;
    try {retest(focus);} catch (...) {fit_mode();throw;}
}
void StudioTailoring::advance() {
    report_.reset();
    if (testing_) {
        if (!physical_) throw std::runtime_error("Switch to Cloth to simulate this pose.");
        for (auto& layer:layers_) {
            if (layer.cut.slot==0 && layers_.front().cut.slot==1)
                layer.fit.update_layer(layers_.front().fit,0);
            layer.fit.gravity=preview_.gravity;
            layer.fit.self_contact=preview_.self_contact;
            layer.fit.step(layer.cut);
            preview_.update_layer(layer.fit,layer.first);
        }
        preview_.step(active_pattern_);
    } else {
        auto_.clear();
        sim.step(pattern);
        dirty=true;
    }
}
void StudioTailoring::focus(V3 target) {
    if (!(glm::length(target)<10)) throw std::runtime_error("Invalid camera target.");
    focus_=target;
}
void StudioTailoring::camera(float degrees,float pitch,float zoom) {
    if (!(std::abs(degrees)<=360 && std::abs(pitch)<=84 && zoom>=.5f && zoom<=7.f))
        throw std::runtime_error("Invalid view rotation or zoom.");
    angle_=glm::radians(degrees);
    pitch_=glm::radians(pitch);
    scale_=zoom;
}
void StudioTailoring::save_stroke() {
    stroke_=false;
    last_dab_.reset();
    if (!change_) return;
    undo_.push_back(std::move(*change_));
    if (undo_.size()>16) undo_.pop_front();
    change_.reset();
    redo_.clear();
    dirty=true;
    retest(false);
}
void StudioTailoring::reset_weights() {
    if (!manual()) return;
    remember();
    manual_.clear();
    save_stroke();
}
void StudioTailoring::learn_weights(float factor) {
    if (!testing_ || !physical_ || stroke_ || pose_==0)
        throw std::runtime_error("Run Cloth on a bent pose first.");
    auto skin=preview_.learn(sim,weights(),factor);
    remember();
    manual_=std::move(skin);
    physical_=false;
    save_stroke();
    (void)check();
}
const FitReport& StudioTailoring::check() {
    play=false;
    report_=active().inspect();
    return *report_;
}
void StudioTailoring::report_controls() {
    if (ImGui::Checkbox("Thickness map",&thickness_map_)) thickness_map(thickness_map_);
    ImGui::SetItemTooltip("Thickness after compression, including the lining and fill. Hover over the cloth in 3D to measure it.");
    if (ImGui::Button("Check clipping")) (void)check();
    ImGui::SetItemTooltip("Red points lie over 1 mm inside the body. Pink rings mark crossings with skin, a lower layer or the seat. Amber marks self-intersections.");
    if (!report_) return;
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {report_.reset();return;}
    const auto& report=*report_;
    if (report.markers.empty()) ImGui::TextColored({.44f,.83f,.63f,1},"No body hits deeper than 1 mm");
    else {
        ImGui::TextColored({1.f,.51f,.36f,1},"Inside > 1 mm    %u points   %u centres",report.vertices,report.centres);
        ImGui::Text("Max %.1f mm   /   %s",report.depth_mm,pattern.panels[sim.sheet().points[report.deepest].panel].name.c_str());
        if (ImGui::SmallButton("Focus deepest")) {
            sampled_=report.deepest;
            focus_=active().sheet().positions[report.deepest];
            scale_=3.7f;
        }
    }
    ImGui::TextDisabled("Stretch    p95 %.1f%%    peak %.1f%%",100*report.p95_strain,
                        100.f * *std::ranges::max_element(active().strain()));
    if (report.hand_crossings) {
        ImGui::TextColored({1,.7f,.34f,1},"Hand crosses body   %u faces",report.hand_crossings);
        ImGui::TextWrapped("The pose itself overlaps. Try Arm spread to inspect the cloth with more space.");
    }
    if (report.seat_gap_mm)
        ImGui::Text("Seat clearance    %.1f mm",*report.seat_gap_mm);
    if (report.underlayers)
        ImGui::Text("Underlayers   %u points   %u centres",report.under_vertices,report.under_centres);
    if (!report.intersections.empty()) {
        ImGui::TextColored({1,.51f,.81f,1},"Crossing skin %u   /   layers or seat %u",
                           report.shell_body_faces,report.shell_support_faces);
        if (ImGui::SmallButton("Focus contact")) {
            focus_=active().sheet().positions[report.intersections.front()];
            scale_=3.7f;
        }
    }
    if (report.shell_crossings) {
        ImGui::TextColored({1,.73f,.36f,1},"Cloth crossings    %u pairs",report.shell_crossings);
        if (ImGui::SmallButton("Focus crossing")) {
            focus_=active().sheet().positions[report.folds.front()];
            scale_=3.7f;
        }
    } else ImGui::TextDisabled("No crossing triangles in this garment");
}
void StudioTailoring::paint(Id point,Id joint,Id mode,float radius,float strength,float weight) {
    if (!testing_) throw std::runtime_error("Open Pose & weights first.");
    if (point>=sim.sheet().points.size() || joint>=sim.body().bones) throw std::runtime_error("Unknown point or bone.");
    if (!strength) return;
    report_.reset();
    remember();
    try {
        if (!manual()) manual_=weights();
        painter_.apply(sim.sheet(),manual_,sim.body().rig,point,joint,mode,radius,strength,weight);
        joint_=joint;
        if (radius>0) {brush_mode_=mode;radius_=radius;strength_=strength;weight_=weight;}
        sampled_=point;
        if (!stroke_) save_stroke();
    } catch (const std::exception& e) {abort(e.what());throw;}
}
V3 StudioTailoring::heat_color(Id point) const {
    return ramp(influence((manual()?manual_:auto_).at(point),joint_));
}
void StudioTailoring::touch_weights(ImDrawList& d,std::optional<Id> under,float scale) {
    const auto& io=ImGui::GetIO();
    if (under) {
        const auto pos=fabric_[*under].p;
        d.AddCircle({pos.x,pos.y},std::max(4.f,radius_*scale),IM_COL32(252,248,226,225),42,1.6f);
        d.AddCircleFilled({pos.x,pos.y},2.5f,IM_COL32(255,255,255,255));
        hint_="Left drag   Paint     Ctrl + click   Pick strongest bone     Shift + drag   Smooth     Right drag   Orbit";
        if (ImGui::IsMouseClicked(0)) {
            sampled_=*under;
            if (io.KeyCtrl) {
                const auto& sk=weights()[*under];
                joint_=sk.joints[std::max_element(sk.weights.begin(),sk.weights.end())-sk.weights.begin()];
            } else {stroke_=true;play=false;}
        }
        if (stroke_ && ImGui::IsMouseDown(0) && under!=last_dab_) {
            const auto mode=brush_mode_;
            paint(*under,joint_,io.KeyShift?3:mode,radius_,strength_,weight_);
            brush_mode_=mode;
            last_dab_=under;
        }
    }
    if (stroke_ && !ImGui::IsMouseDown(0)) save_stroke();
}
void StudioTailoring::pose_controls() {
    ImGui::TextColored(studio::blue,"POSE TEST");
    ImGui::SameLine();
    ImGui::TextDisabled("%s",poses[pose_]);
    if (pose_==clip_pose) {
        ImGui::TextWrapped("%s",clip_.name.c_str());
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##time",&time_,0,clip_.duration_seconds,"Time   %.3f s",ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit()) retest(false);
        const float frame=1.f/std::max(1.f,clip_.ticks_per_second);
        if (ImGui::Button("Prev frame")) {time_=std::max(0.f,time_-frame);retest(false);}
        ImGui::SameLine();
        if (ImGui::Button("Next frame")) {time_=std::min(clip_.duration_seconds,time_+frame);retest(false);}
    }
    ImGui::BeginDisabled(pose_==0);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##blend",&blend_,0,1,"Pose blend   %.2f",ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) retest(true);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##spread",&spread_,0,30,"Arm spread   %.1f deg",ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) retest(false);
    ImGui::SetItemTooltip("Rotate the arms out in this preview. The original animation and bind fitting stay unchanged.");
    if (spread_>0) {
        ImGui::TextColored({1,.76f,.35f,1},"Adjusted preview");
        ImGui::SameLine();
        if (ImGui::SmallButton("Original pose")) {spread_=0;retest(false);}
    }
    ImGui::EndDisabled();
    if (physical_) {
        ImGui::Text("Cloth   %u steps    %.3f m/s",preview_.steps(),preview_.speed());
        ImGui::TextWrapped("Gravity, seams and contacts are active. Use Skin only to see the baked rig without corrections.");
    } else ImGui::TextWrapped("Skin only shows the four bone influences used by the baked mesh. Switch to Cloth to settle folds.");
    report_controls();
    if (physical_ && pose_!=0) {
        ImGui::BeginDisabled(!preview_.steps() || stroke_);
        if (ImGui::Button("Fit weights to drape")) learn_weights(learn_strength_);
        ImGui::SetItemTooltip("Approximate this drape with existing joint weights and switch to Skin only. Recheck other poses. Undo restores the previous weights.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##learn",&learn_strength_,.05f,1.f,"Mix %.2f",ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
    }
    ImGui::Separator();
    ImGui::TextColored(studio::blue,"ANIMATION WEIGHTS");
    ImGui::SameLine();ImGui::TextDisabled("%s",manual()?"Edited":"Auto");
    if (ImGui::Checkbox("Paint weights",&heat_) && heat_) strain_=thickness_map_=false;
    ImGui::SameLine();
    ImGui::BeginDisabled(!manual() || stroke_);
    if (ImGui::Button("Reset to auto")) reset_weights();
    ImGui::EndDisabled();
    const auto& rig=sim.body().rig;
    const auto label=[&](Id k){return rig.bones[k].name.c_str();};
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##bone",label(joint_))) {
        ImGui::InputTextWithHint("##query","Find bone",search_.data(),search_.size());
        for (Id b=0;b<rig.bones.size();++b) {
            if (!match(label(b),search_.data())) continue;
            ImGui::PushID(int(b));
            if (ImGui::Selectable(label(b),b==joint_)) {joint_=b;heat_=true;strain_=thickness_map_=false;}
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const float width=ImGui::GetContentRegionAvail().x;
    const auto pos=ImGui::GetCursorScreenPos();
    auto& list=*ImGui::GetWindowDrawList();
    const auto color=[](float x){
        const auto c=ramp(x);
        return ImGui::ColorConvertFloat4ToU32({c.r,c.g,c.b,1});
    };
    for (Id i=0;i<4;++i) {
        const auto a=color(i*.25f),b=color((i+1)*.25f);
        list.AddRectFilledMultiColor({pos.x+width*i*.25f,pos.y+5},{pos.x+width*(i+1)*.25f,pos.y+16},a,b,b,a);
    }
    ImGui::Dummy({width,18});
    ImGui::TextDisabled("0%%");ImGui::SameLine(width*.5f-10);ImGui::TextDisabled("50%%");
    ImGui::SameLine(width-34);ImGui::TextDisabled("100%%");
    for (Id j=0;j<brushes.size();++j) {
        if (j) ImGui::SameLine(0,4);
        if (j==brush_mode_) ImGui::PushStyleColor(ImGuiCol_Button,studio::accent);
        const bool selected=ImGui::Button(brushes[j],{(width-12)*.25f,0});
        if (j==brush_mode_) ImGui::PopStyleColor();
        if (selected) {heat_=true;strain_=thickness_map_=false;brush_mode_=j;}
    }
    ImGui::PushItemWidth(-1);
    float cm=radius_*100;
    if (ImGui::SliderFloat("##radius",&cm,.5f,35,"Radius   %.1f cm",ImGuiSliderFlags_AlwaysClamp)) radius_=cm*.01f;
    ImGui::SliderFloat("##opacity",&strength_,0,1,"Strength   %.2f",ImGuiSliderFlags_AlwaysClamp);
    if (brush_mode_==0) ImGui::SliderFloat("##target",&weight_,0,1,"Target   %.2f",ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopItemWidth();
    ImGui::TextDisabled("Ctrl + click   Pick bone   /   Shift   Smooth");
    if (sampled_) {
        ImGui::Separator();
        ImGui::Text("Point %u   /   %s",*sampled_,pattern.panels[sim.sheet().points[*sampled_].panel].name.c_str());
        const auto& skin=weights()[*sampled_];
        for (Id j=0;j<4;++j) if (skin.weights[j]>0) {
            auto joint=skin.joints[j];
            ImGui::PushID(int(j));
            if (ImGui::Selectable(label(joint),joint_==joint,0,{width-76,0})) joint_=joint;
            ImGui::SameLine(width-62);
            ImGui::Text("%5.1f%%",skin.weights[j]*100);
            ImGui::PopID();
        }
        ImGui::BeginDisabled(stroke_);
        ImGui::SetNextItemWidth(width-118);
        if (ImGui::InputFloat("##exact",&weight_,0,0,"%.4f"))
            weight_=std::clamp(weight_,0.f,1.f);
        ImGui::SetItemTooltip("Target weight for the selected bone, from 0 to 1.");
        ImGui::SameLine();
        if (ImGui::Button("Set on point")) paint(*sampled_,joint_,0,0,1,weight_);
        ImGui::SetItemTooltip("Set only this point and its sewn copies. Other bone weights are normalised.");
        ImGui::EndDisabled();
    }
    ImGui::Separator();
    ImGui::TextWrapped("Bake stores the bind fit and edited weights. This test pose stays in Tailor.");
}
} // namespace nane
