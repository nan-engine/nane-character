#include "character_studio_shell.hpp"
#include "hair_bake.hpp"
#include "tailoring.hpp"
#include "studio_widgets.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <stdexcept>

namespace nane {
using namespace tailoring;
using Json=nlohmann::json;
bool CharacterStudioShell::tailoring_available() const {
    return !soma_ && !motion_.process && !ai_in_flight_.load() && (!imported_ || (motion_.has_body && !motion_.profile_path.empty()));
}

void CharacterStudioShell::draw_tailoring_patterns() {
    ImGui::BeginDisabled(!tailoring_available() || tailoring_.has_value());
    ImGui::SeparatorText("New garment");
    ImGui::TextWrapped("Choose a pattern to fit in Tailor. Use Bake & return to put it on.");
    if (ImGui::BeginTable("##patterns",2,ImGuiTableFlags_SizingStretchSame)) {
        for (Id i=0;i<styles.size();++i) {
            ImGui::TableNextColumn();
            if (!ImGui::Button(styles[i],{-1,24})) continue;
            open_tailoring();
            if (!tailoring_) continue;
            try {tailoring_->start(draft(tailoring_->sim.body(),i));}
            catch (const std::exception& e) {tailoring_.reset();set_status(e.what(),EditorTone::danger);}
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText("Custom fit");
    if (studio::action("Open Tailor")) open_tailoring();
    ImGui::EndDisabled();
}

void CharacterStudioShell::open_tailoring() {
    if (!tailoring_available() || tailoring_) return;
    try {
        StudioTailoring edit;
        if (imported_) {
            const auto key=std::filesystem::path(std::u8string(imported_->model.begin(),imported_->model.end()));
            const auto model=imported_->root/key;
            auto loaded=load_cooked_model_asset(imported_->root,key);
            if (!loaded) throw std::runtime_error(loaded.error().message);
            edit.bake_options=export_options(model);
            edit.init(fitting_body(model,loaded.value()),load_gnm_outfit(model,Id(imported_->skeleton.bones.size())));
        } else {
            edit.init(mannequin(package_),package_.tailored);
        }
        const auto clip=std::ranges::find(preview_clips_,preview_clip(),&AnimationClip::name);
        if (clip!=preview_clips_.end()) edit.clip(*clip,preview_time());
        tailoring_.emplace(std::move(edit));
    } catch (const std::exception& e) { set_status(e.what(),EditorTone::danger); }
}
void CharacterStudioShell::apply_tailoring(Outfit outfit) {
    if (imported_) {
        ScopedTempPreviewDir staged;
        std::string error;
        if (!staged.create("nane_character_tailor",error)) throw std::runtime_error(error);
        const auto model=imported_->root/std::filesystem::path(std::u8string(imported_->model.begin(),imported_->model.end()));
        const auto options=tailoring_?tailoring_->bake_options:export_options(model);
        if (const auto groom=hair::body_design(model);groom && groom->collisions) {
            // The outgoing garment can own contact vertices. Remove their
            // references before replacing its topology and fit the same
            // editable design against the actual new garment.
            hair::stage_body(model,staged.dir/"body",std::nullopt);
            stage_gnm(staged.dir/"body/studio.naneasset.json",staged.dir/"dressed",outfit,options);
            hair::stage_body(staged.dir/"dressed/studio.naneasset.json",staged.dir/"graft",groom);
        } else stage_gnm(model,staged.dir/"graft",outfit,options);
        if (tailoring_ && tailoring_->include_motion)
            include_clip(staged.dir/"graft/studio.naneasset.json",tailoring_->selected_clip());
        motion_.preview_import(*this,staged.dir/"graft/studio.naneasset.json",true);
        gnm_edit_dir_=std::move(staged);
        motion_.imported_head_dirty=true;
    } else {
        package_.tailored=std::move(outfit);
        preview_matches_document_=false;
        request_preview_rebuild();
    }
    mark_package_dirty();
    set_status("Wardrobe updated. Ctrl+S saves the pattern and updates the game mesh.",EditorTone::success);
}

Json CharacterStudioShell::tailoring_command(const Json& j) {
    const auto action=j.at("action").get<std::string>();
    const auto index=[&](const char* key) {
        const auto& value=j.at(key);
        if (!value.is_number_integer() || value<0 || value>UINT32_MAX) throw std::runtime_error("Invalid index.");
        return value.get<Id>();
    };
    const auto steps=j.contains("steps")?index("steps"):action=="step"?1U:action=="grab"?12U:0U;
    if (steps>600) throw std::runtime_error("Use 0 to 600 fitting steps.");
    if (j.contains("point")) (void)index("point");
    if (j.contains("slot") && index("slot")>=slots.size()) throw std::runtime_error("Unknown garment slot.");
    if (action=="material") {
        const auto slot=j.at("slot").get<int>();
        if (slot<0 || slot>=int(slots.size())) throw std::runtime_error("Unknown garment slot.");
        std::optional<Id> preset;
        if (j.contains("fabric")) {
            const auto it=std::ranges::find(fabrics,j.at("fabric").get<std::string>());
            if (it==fabrics.end()) throw std::runtime_error("Unknown fabric.");
            preset=Id(it-fabrics.begin());
        }
        std::optional<V3> tint;
        if (j.contains("tint")) {
            const auto& rgb=j.at("tint");
            if (!rgb.is_array() || rgb.size()!=3) throw std::runtime_error("Expected three RGB channels.");
            tint=V3(rgb.at(0).get<float>(),rgb.at(1).get<float>(),rgb.at(2).get<float>());
        }
        change_garment(Id(slot),tint,preset);
        return {{"slot",slot},{"dirty",true}};
    }
    if (action=="open") {
        if (!tailoring_available()) throw std::runtime_error("Open a template or GNM Body and finish pending jobs.");
        open_tailoring();
        if (!tailoring_) throw std::runtime_error(status_message_);
    }
    if (!tailoring_) throw std::runtime_error("Open tailoring first.");
    auto& room=*tailoring_;
    if (action=="open") {
        if (j.contains("slot")) room.choose(j.at("slot").get<Id>());
        if (j.contains("style")) {
            const auto style=std::ranges::find(styles,j.at("style").get<std::string>());
            if (style==styles.end()) throw std::runtime_error("Unknown garment style.");
            room.start(draft(room.sim.body(),Id(style-styles.begin())));
        }
        room.play=false;
    } else if (action=="footwear") {
        auto spec=footwear_json(room.pattern.footwear);
        const auto& fields=j.at("footwear");
        if (!fields.is_object() || fields.empty()) throw std::runtime_error("Supply footwear settings.");
        for (const auto& [key,value]:fields.items()) spec.at(key)=value;
        room.set_footwear(read_footwear(spec));
    } else if (action=="measure") {
        if (room.testing() || !room.pattern.block) throw std::runtime_error("Choose an accessory in bind pose.");
        const auto& values=j.at("dimensions");
        if (!values.is_object() || values.empty()) throw std::runtime_error("Supply accessory dimensions.");
        auto dimensions=room.pattern.dimensions;
        Id count=0,i=0;
        for (auto m:measures(*room.pattern.block)) {
            if (values.contains(m.key)) {
                dimensions[i]=values.at(m.key).get<float>();
                ++count;
            }
            ++i;
        }
        if (count!=values.size()) throw std::runtime_error("Unknown measurement.");
        room.recut(resize_accessory(room.pattern,room.sim.body(),dimensions),false);
        room.play=false;
    } else if (action=="fabric") {
        if (room.testing()) throw std::runtime_error("Return to fit before changing the fabric.");
        auto p=room.pattern;
        const auto preset=j.value("fabric",std::string());
        const auto it=std::ranges::find(fabrics,preset);
        if (!preset.empty() && it==fabrics.end()) throw std::runtime_error("Unknown fabric.");
        const auto panel=j.contains("panel")?index("panel"):UINT32_MAX;
        if (j.contains("panel") && panel>=p.panels.size()) throw std::runtime_error("Unknown panel.");
        for (Id i=0;i<p.panels.size();++i) if (panel==UINT32_MAX || panel==i) {
            auto& f=p.panels[i].fabric;
            if (it!=fabrics.end()) set_fabric(f,Id(it-fabrics.begin()));
            f.ease=j.value("ease",f.ease);
            f.length_ease=j.value("length_ease",f.length_ease);
            f.density=j.value("density",f.density);
            f.bend=j.value("bend",f.bend);
            f.damping=j.value("damping",f.damping);
            f.recovery=j.value("recovery",f.recovery);
            f.lining=j.value("lining",f.lining);
            f.fill=j.value("fill",f.fill);
            f.softness=j.value("softness",f.softness);
            f.quilt=j.value("quilt",f.quilt);
            f.crease=j.value("crease",f.crease);
            f.stretch=j.value("stretch",f.stretch);
            f.weft=j.value("weft",f.weft);
            f.thickness=j.value("thickness",f.thickness);
        }
        validate(p);
        room.recut(std::move(p));
        room.play=false;
    } else if (action=="pattern" || action=="recut") {
        auto p=fit_pattern(j.at("pattern"),room.sim.body(),action=="pattern" && j.value("grade",true));
        if (action=="recut") room.recut(std::move(p));
        else room.start(std::move(p));
        room.play=false;
        room.dirty=true;
    } else if (action=="fit") {
        room.fit_mode();
    } else if (action=="capture" || action=="refine") {
        room.capture_drape(action=="refine");
    } else if (action=="remove_capture") {
        room.remove_drape(index("sample"),j.value("with_layers",true));
    } else if (action=="learn") {
        room.learn_weights(j.value("strength",.65f));
        room.play=false;
    } else if (action=="pose" || action=="weights") {
        const auto choose=[&](const auto& choices,const char* property,Id fallback){
            if (!j.contains(property)) return fallback;
            const auto it=std::ranges::find(choices,j.at(property).get<std::string>());
            if (it==choices.end()) throw std::runtime_error(std::string("Unknown ")+property);
            return Id(it-choices.begin());
        };
        const auto& bones=room.sim.body().rig.bones;
        Id bone=room.joint();
        if (j.contains("bone")) {
            if (j.at("bone").is_number_integer()) bone=index("bone");
            else {
                const auto it=std::ranges::find(bones,j.at("bone").get<std::string>(),&SkeletonBone::name);
                bone=Id(it-bones.begin());
            }
            if (bone>=bones.size()) throw std::runtime_error("Unknown bone.");
        }
        if (j.contains("clip") || j.contains("time")) {
            const auto name=j.value("clip",room.clip_name());
            const auto clip=std::ranges::find(preview_clips_,name,&AnimationClip::name);
            if (clip==preview_clips_.end()) throw std::runtime_error("Unknown animation clip.");
            room.clip(*clip,j.value("time",room.clip_time()));
        }
        if (j.contains("corrected")) room.corrections(j.at("corrected").get<bool>());
        room.test_pose(choose(poses,"pose",j.contains("clip")?clip_pose:room.pose_index()),j.value("blend",room.blend()),
            j.value("drape",room.draping()),j.value("heat",action=="weights" || room.painting()),bone,
            j.contains("arm_spread")?std::optional(j.at("arm_spread").get<float>()):std::nullopt);
        if (action=="weights") {
            if (j.value("reset",false)) room.reset_weights();
            else if (j.contains("point") && j.contains("mode")) {
                room.paint(index("point"),bone,choose(brushes,"mode",0),j.value("radius",.08f),
                    j.value("strength",1.f),j.value("target",1.f));
            }
        }
        room.play=false;
    } else if (action=="grab" || action=="pin") {
        if (room.testing()) throw std::runtime_error("Return to fit before moving the cloth.");
        const auto i=j.at("point").get<Id>();
        const auto target=j.at("target").get<std::array<float,3>>();
        const V3 x{target[0],target[1],target[2]};
        if (!(glm::length(x)<5)) throw std::runtime_error("Invalid target.");
        if (action=="pin") room.set_pin(i,x);
        else room.sim.grab(i,x,std::clamp(j.value("radius",.06f),.003f,.3f));
    } else if (action=="cancel") {
        tailoring_.reset();
        return {{"cancelled",true}};
    } else if (action=="bake" || action=="remove") {
        room.bake_options.full_body=j.value("full_body",room.bake_options.full_body);
        room.bake_options.pose_clips=j.value("pose_clips",room.bake_options.pose_clips);
        room.include_motion=j.value("include_clip",room.include_motion);
        if (room.include_motion && (!imported_ || room.clip_name().empty()))
            throw std::runtime_error("Select an animation on a GNM body to include it.");
        using R=StudioTailoring::Result;
        auto next=room.finish(action=="bake"?R::bake:R::remove);
        const auto count=next.size();
        apply_tailoring(std::move(next));
        tailoring_.reset();
        return {{"garments",count},{"dirty",true}};
    } else if (action!="state" && action!="step") throw std::runtime_error("Unknown tailoring action.");
    if (j.contains("wireframe")) room.wireframe(j.at("wireframe").get<bool>());
    if (j.contains("thickness_map")) room.thickness_map(j.at("thickness_map").get<bool>());
    if (j.contains("yaw") || j.contains("pitch") || j.contains("zoom"))
        room.camera(j.value("yaw",12.f),j.value("pitch",3.f),j.value("zoom",1.f));
    if (j.contains("focus")) {
        const auto target=j.at("focus").get<std::array<float,3>>();
        room.focus({target[0],target[1],target[2]});
    }
    try {
        for (Id i=0;i<steps;++i) room.advance();
    } catch (...) {
        room.sim.release();
        throw;
    }
    room.sim.release();
    const auto& fit=room.active();
    const auto& sheet=fit.sheet();
    const auto worst=std::ranges::max_element(fit.strain());
    Json result{{"pattern",portable_pattern(room.pattern,room.sim.body())},{"points",sheet.positions.size()},
        {"triangles",sheet.faces.size()},{"steps",fit.steps()},{"speed",fit.speed()},
        {"garments",room.outfit.size()},{"max_strain",*worst},{"strain_point",worst-fit.strain().begin()},
        {"pose",room.testing()?poses[room.pose_index()]:"Fit"},{"manual_weights",room.manual()},
        {"drape",room.draping()},{"thickness_map",room.thickness_map()}};
    float minimum=1.f,maximum=0;
    for (Id i=0;i<sheet.points.size();++i) {
        const float thickness=fit.shell().displayed_depth(i);
        minimum=std::min(minimum,thickness);
        maximum=std::max(maximum,thickness);
    }
    result["full_body"]=room.bake_options.full_body;
    result["pose_clips"]=room.bake_options.pose_clips;
    result["corrected"]=room.corrected();
    auto& samples=result["captures"]=Json::array();
    const auto mix=room.corrected()?drape_mix(room.samples(),room.sim.body().rig,fit.motion()):PoseMix{};
    for (Id i=0;i<room.samples().size();++i)
        samples.push_back({{"label",room.samples()[i]->label},{"weight",mix[i]},
                           {"time_seconds",room.samples()[i]->time_seconds},{"fold_turns",room.samples()[i]->turns.size()}});
    result["min_thickness_mm"]=1000*minimum;
    result["max_thickness_mm"]=1000*maximum;
    if (has_footwear(room.pattern)) {
        result["footwear"]=footwear_json(room.pattern.footwear);
    }
    if (has_details(room.pattern)) result["detail_triangles"]=room.detail_mesh().faces.size();
    result["shell_vertices"]=fit.shell().positions.size();
    result["shell_triangles"]=fit.shell().faces.size();
    if (!sheet.gauge.empty()) {
        const auto [lo,hi]=std::ranges::minmax_element(sheet.gauge);
        result["min_textile_mm"]=1000.f * *lo;
        result["max_textile_mm"]=1000.f * *hi;
    }
    if (!sheet.loft.empty()) {
        const auto [lo,hi]=std::ranges::minmax_element(sheet.loft);
        result["min_fill_mm"]=1000.f * *lo;
        result["max_fill_mm"]=1000.f * *hi;
    }
    if (room.testing()) {
        result["arm_spread"]=room.spread();
        result["bone"]=room.joint();
        result["bone_name"]=fit.body().rig.bones.at(room.joint()).name;
        if (room.pose_index()==clip_pose) {
            result["clip"]=room.clip_name();
            result["time"]=room.clip_time();
        }
    }
    if (const auto& learned=room.learn_report()) {
        const auto& r=*learned;
        const auto& w=r.weights;
        const auto state=[](const FitReport& fit) {
            return Json{{"depth_mm",fit.depth_mm},{"under_depth_mm",fit.under_depth_mm},
                        {"inside",fit.vertices},{"centers_inside",fit.centres},{"shell_crossings",fit.shell_crossings},
                        {"shell_body_crossings",fit.shell_body_faces},{"shell_support_crossings",fit.shell_support_faces}};
        };
        Json panels=Json::array();
        for (Id i=0;i<r.panels.size();++i) {
            const auto& p=r.panels[i];
            panels.push_back({{"id",i},{"name",room.pattern.panels[i].name},{"points",p.points},{"changed",p.changed},
                {"before_rms_mm",p.before_mm},{"after_rms_mm",p.after_mm},{"worst_mm",p.worst_mm}});
        }
        Json reasons=Json::object();
        constexpr std::array keys{"single","residual","body","support","fold","strain","uncertified"};
        for (Id i=0;i<keys.size();++i) reasons[keys[i]]=w.reasons[i];
        result["learn_report"]={{"before",state(r.before)},{"cloth",state(r.cloth)},{"after",state(r.after)},
            {"points",w.points},{"single",w.single},{"near_rigid",w.near_rigid},{"examples",w.examples},
            {"expanded",w.expanded},{"changed",w.changed},{"poses",w.poses},
            {"rejected",w.rejected},{"limited",w.limited},{"reasons",std::move(reasons)},{"panels",std::move(panels)}};
    }
    if (j.value("check",false)) {
        const auto& report=room.check();
        result["hand_body_crossings"]=report.hand_crossings;
        result["arm_body_crossings"]=report.arm_crossings;
        result["inside"]=report.vertices;
        result["centers_inside"]=report.centres;
        result["depth_mm"]=report.depth_mm;
        if (report.seat_gap_mm) result["seat_gap_mm"]=*report.seat_gap_mm;
        result["deepest"]=report.deepest;
        result["p95_strain"]=report.p95_strain;
        result["underlayers"]=report.underlayers;
        result["under_inside"]=report.under_vertices;
        result["under_centers_inside"]=report.under_centres;
        result["under_depth_mm"]=report.under_depth_mm;
        result["self_crossings"]=report.crossings;
        result["body_crossings"]=report.body_faces;
        result["support_crossings"]=report.support_faces;
        result["shell_crossings"]=report.shell_crossings;
        const auto& pairs=report.shell_pairs;
        result["shell_pairs"]={{"outer_outer",pairs[0]},{"outer_lining",pairs[1]},{"outer_rim",pairs[2]},
                               {"lining_lining",pairs[3]},{"lining_rim",pairs[4]},{"rim_rim",pairs[5]}};
        const auto surfaces=[](const auto& faces) {
            return Json{{"outer",faces[0]},{"lining",faces[1]},{"rim",faces[2]}};
        };
        result["body_by_surface"]=surfaces(report.body_by_surface);
        result["support_by_surface"]=surfaces(report.support_by_surface);
        const auto& peak=report.peak;
        if (peak.ratio>0) result["peak_link"]={{"id",peak.link},{"points",{peak.a,peak.b}},{"panel",peak.panel},
            {"rest_mm",1000*peak.rest},{"length_mm",1000*peak.length},{"strain",peak.ratio},{"seam",peak.seam}};
        result["shell_body_crossings"]=report.shell_body_faces;
        result["shell_support_crossings"]=report.shell_support_faces;
        if (j.value("surface",false)) {
            result["penetrating_points"]=report.markers;
            result["crossing_points"]=report.intersections;
            result["fold_points"]=report.folds;
        }
    }
    if (j.value("surface",false)) {
        // Optional snapshot for offline checks. Keep normal tool replies small.
        auto& xyz=result["surface"]=Json::array();
        for (auto v:sheet.positions) xyz.push_back({v.x,v.y,v.z});
        auto& chart=result["vertices"]=Json::array();
        for (const auto& v:sheet.points) chart.push_back({v.panel,v.weld,{v.local.x,v.local.y}});
        result["faces"]=sheet.faces;
        auto& outside=result["exterior"]=Json::array();
        for (Id i=0;i<sheet.points.size();++i) {
            const auto v=fit.shell().positions[i];
            outside.push_back({v.x,v.y,v.z});
        }
    }
    if (j.contains("point")) {
        const auto i=j.at("point").get<Id>();
        const auto x=sheet.positions.at(i);
        result["position"]={x.x,x.y,x.z};
        result["panel"]=sheet.points.at(i).panel;
        result["local"]={sheet.points[i].local.x,sheet.points[i].local.y};
        const auto& skin=room.weights().at(i);
        result["joints"]=skin.joints;
        result["weights"]=skin.weights;
        result["influence"]=influence(skin,room.joint());
    }
    return result;
}

} // namespace nane
