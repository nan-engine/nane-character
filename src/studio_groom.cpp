#include "character_studio_shell.hpp"
#include "hair_bake.hpp"
#include "png_encoder.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace nane {
using Json=nlohmann::json;
namespace {
std::filesystem::path asset_of(const ImportedCharacter& c) {
    return c.root/std::filesystem::path(std::u8string(c.model.begin(),c.model.end()));
}
Json xyz(hair::V v) {return {v.x,v.y,v.z};}
Json display_state(const Renderer& renderer) {
    const auto settings=renderer.hair_render_settings();
    const auto stats=renderer.hair_draw_stats();
    return {{"mode",to_token(settings.mode)},{"fiber_fraction",settings.fiber_fraction},
            {"simulated_nodes",stats.simulated_nodes},{"guides",stats.guides},{"fibers",stats.fibers}};
}
Json metrics(const hair::BakeStats& b) {
    return {{"guides",b.guides},{"particles",b.particles},{"contacts",b.contacts},
            {"max_stretch",b.max_stretch},{"projected_fibers",b.projected_fibers},
            {"vertices",b.vertices},{"triangles",b.triangles},{"surface_triangles",b.surface_triangles},
            {"face_vertices",b.face_vertices},{"tressfx_guides",b.moving_guides},{"followers",b.followers},
            {"tressfx_points",b.moving_points},{"runtime_fibers",b.runtime_fibers},{"attached_fibers",b.attached_fibers},
            {"tressfx_colliders",b.colliders},
            {"atlas_px",{b.atlas_width,b.atlas_height}},{"surface_px",{b.surface_width,b.surface_height}},
            {"texture_block_bytes",b.texture_bytes}};
}
}

void StudioGroom::change(hair::Design d) {
    before_drag.reset();
    if (undo.size()>=32) undo.erase(undo.begin());
    undo.push_back(std::move(design));
    design=std::move(d);
    redo.clear();
    dirty=true;
    review_current=false;
    result.reset();
}

void CharacterStudioShell::fit_groom() {
    if (!groom_) throw std::runtime_error("Open Groom first.");
    auto& g=*groom_;
    if (g.revision!=package_revision_) throw std::runtime_error("Character changed. Reopen Groom.");
    if (imported_) {
        std::vector<std::uint8_t> bytes;
        g.result=hair::simulate(g.design,hair::read_body(asset_of(*imported_),bytes));
    } else g.result=hair::simulate(g.design,preview_mesh());
}

hair::BakeStats CharacterStudioShell::review_groom() {
    if (!groom_) throw std::runtime_error("Open Groom first.");
    auto& g=*groom_;
    if (g.revision!=package_revision_) throw std::runtime_error("Character changed. Reopen Groom.");
    if (g.design.layers.empty()) throw std::runtime_error("Add a layer or choose a preset first.");
    if (groom_review_ && g.review_current) return groom_review_->stats;
    if (preview_rebuild_requested_ || brush_preview_.dirty() || brush_preview_worker_.pending())
        throw std::runtime_error("Wait for the character preview to finish updating.");
    GroomReview next;
    std::string error;
    if (!next.directory.create("nane_groom_review",error)) throw std::runtime_error(error);
    if (imported_) {
        next.root=next.directory.dir/"graft";
        next.model="studio.naneasset.json";
        next.stats=hair::stage_body(asset_of(*imported_),next.root,g.design);
    } else {
        auto candidate=package_;
        candidate.wardrobe.hair_design=g.design;
        CharacterCookReport report;
        CharacterPreviewGeometry geometry;
        if (!cook_character_preview(candidate,next.directory.dir,report,geometry,error))
            throw std::runtime_error(error);
        next.root=next.directory.dir/"assets";
        next.model=report.model_asset_relative.generic_string();
        next.stats=report.groom;
    }
    auto prepared=prepare_model_asset(next.root,next.model);
    if (!prepared.model) throw std::runtime_error(prepared.error);
    auto node=preview_scene_.node(preview_node_id_);
    if (!node) throw std::runtime_error("Missing preview character.");
    submitted_scene_revision_=0U;
    if (!renderer_.replace_editor_preview_model(prepared,error)) throw std::runtime_error(error);
    set_bind_pose(prepared.model->skeleton,preview_pose_);
    node->get().asset_path=next.model;
    preview_scene_.mark_content_changed();
    groom_review_=std::move(next);
    g.review_current=true;
    return groom_review_->stats;
}

void CharacterStudioShell::restore_groom() {
    if (!groom_review_) return;
    if (auto node=preview_scene_.node(preview_node_id_)) node->get().asset_path=preview_model_rel_;
    set_bind_pose(active_skeleton(),preview_pose_);
    renderer_.reset_editor_asset_cache();
    submitted_scene_revision_=0U;
    preview_scene_.mark_content_changed();
    groom_review_.reset();
    if (groom_) groom_->review_current=false;
}

hair::BakeStats CharacterStudioShell::apply_groom(const std::optional<hair::Design>& design) {
    hair::BakeStats report;
    ScopedTempPreviewDir stage;
    if (imported_ && design && groom_review_ && groom_ && groom_->review_current) {
        stage=std::move(groom_review_->directory);
        report=groom_review_->stats;
    }
    restore_groom();
    if (imported_) {
        if (stage.dir.empty()) {
            std::string error;
            if (!stage.create("nane_character_groom",error)) throw std::runtime_error(error);
            report=hair::stage_body(asset_of(*imported_),stage.dir/"graft",design);
        }
        motion_.preview_import(*this,stage.dir/"graft/studio.naneasset.json",true);
        gnm_edit_dir_=std::move(stage);
        motion_.imported_head_dirty=true;
    } else {
        // A failed bake must leave the open draft editable, and the
        // previous package and its on-disk preview intact.
        auto candidate=package_;
        candidate.wardrobe.hair_design=design;
        BakedPreview preview;
        bake_brush_preview(candidate,preview,{});
        if (!preview.error.empty()) throw std::runtime_error(preview.error);
        if (!preview.prepared.model) throw std::runtime_error("Groom preview could not be prepared.");
        report=preview.report.groom;
        brush_preview_worker_.invalidate();
        brush_preview_.reset();
        install_preview(std::move(preview));
        if (!preview_error_.empty()) throw std::runtime_error(preview_error_);
        package_.wardrobe.hair_design=std::move(candidate.wardrobe.hair_design);
        preview_rebuild_requested_=false;
    }
    mark_package_dirty();
    set_status(design?"Groom baked. Ctrl+S saves the recipe and updates the game model.":
        "Groom removed. Ctrl+S updates the game model.",EditorTone::success);
    return report;
}

void CharacterStudioShell::close_groom() {
    if (!groom_) return;
    restore_groom();
    preview_paused_=groom_->was_paused;
    bind_pose_override_=groom_->was_bind;
    renderer_.set_vertical_fov_degrees(groom_->lens_fov);
    static_cast<void>(renderer_.set_hair_render_settings(groom_->original_display));
    if (groom_->lighting || groom_->light_yaw!=0.F) set_groom_lighting(0,0);
    if (groom_->was_quad) set_four_views(true);
    groom_.reset();
    update_orbit_camera();
}

void CharacterStudioShell::set_groom_lighting(int lighting,float azimuth) {
    if (!groom_) throw std::runtime_error("Open Groom first.");
    auto& g=*groom_;
    const std::array<glm::vec3,3> portrait{{{1.39F,2.50F,.99F},{-1.45F,1.87F,1.71F},{-.94F,2.26F,-1.05F}}};
    const std::array<glm::vec3,3> rim{{{1.02F,2.38F,1.64F},{-.77F,2.21F,-1.1F},{1.03F,2.05F,-.73F}}};
    const auto& points=lighting==2?rim:lighting==1?portrait:g.light_positions;
    const auto intensity=lighting==2?std::array{6.2F,15.F,6.4F}:
                         lighting==1?std::array{11.7F,2.3F,9.2F}:g.light_powers;
    const float c=std::cos(glm::radians(azimuth)),s=std::sin(glm::radians(azimuth));
    for (std::size_t i=0;i<studio_lights_.size();++i) if (auto node=preview_scene_.node(studio_lights_[i])) {
        const auto p=points[i];
        node->get().transform.translation={c*p.x+s*p.z,p.y,c*p.z-s*p.x};
        node->get().light.intensity_candela=intensity[i];
    }
    renderer_.set_camera_exposure_offset_ev(g.initial_ev-(lighting==1?.17F:lighting==2?.36F:0.F));
    renderer_.request_exposure_reset();
    g.lighting=lighting;
    g.light_yaw=azimuth;
    preview_scene_.mark_content_changed();
}

Json CharacterStudioShell::groom_schema() {
    return {{"name","groom"},{"description","Design scalp and facial hair on templates and GNM Body. Call schema for settings, open with a preset or design, set layers, edit guides, simulate, inspect, bake into preview, then save_character to publish. Coordinates in mm from eye midpoint."},
        {"inputSchema",{{"type","object"},{"required",{"action"}},{"properties",{
            {"action",{{"type","string"},{"enum",{"schema","open","state","preset","replace","set","add","drop","edit","undo","redo","simulate","inspect","view","display","preview","restore","capture","capture_state","bake","remove","cancel"}}}},
            {"mode",{{"type","string"},{"enum",{"mesh","motion","full"}}}},
            {"fiber_fraction",{{"type","number"},{"minimum",0},{"maximum",1}}},
            {"preset",{{"type","string"},{"enum",hair::presets}}},{"design",{{"type","object"}}},
            {"layer",{{"type","string"}}},{"settings",{{"type","object"}}},{"edit",{{"type","object"}}},
            {"guide",{{"type","integer"}}},{"start",{{"type","integer"}}},{"limit",{{"type","integer"}}},
            {"yaw",{{"type","number"}}},{"pitch",{{"type","number"}}},{"distance",{{"type","number"}}},
            {"lighting",{{"type","string"},{"enum",StudioGroom::lights}}},
            {"panel",{{"type","string"},{"enum",{"layer","simulation"}}}},
            {"light_yaw",{{"type","number"},{"minimum",-360},{"maximum",360}}},
            {"focus",{{"type","array"}}},{"overlay",{{"type","boolean"}}},{"steps",{{"type","integer"}}},
            {"include_ui",{{"type","boolean"}}},{"solo",{{"type","boolean"}}}
        }}}}};
}

Json CharacterStudioShell::groom_command(const Json& j) {
    const auto action=j.at("action").get<std::string>();
    if (action=="schema") {
        auto result=hair::schema();
        result["display"]={{"modes",{"mesh","motion","full"}},{"fiber_fraction",{0,1}}};
        return result;
    }
    if (action=="capture" || action=="capture_state") {
        auto& c=groom_capture_;
        if (action=="capture") {
            if (!mcp_stdio_enabled_ || !screenshot_output_path_.empty())
                throw std::runtime_error("Use --mcp-stdio without --screenshot.");
            if (c.busy) throw std::runtime_error("Capture already pending. Poll capture_state.");
            if (c.workspace.dir.empty() && !c.workspace.create("nane_groom_view",c.error))
                throw std::runtime_error(c.error);
            c.panel=j.value("include_ui",false);
            c.ready=c.requested=false;
            c.frames=0;
            c.error.clear();
            c.busy=true;
        }
        const auto path=(c.workspace.dir/"view.png").generic_u8string();
        return {{"pending",c.busy},{"ready",c.ready},{"error",c.error},
                {"gpu_frame_ms",last_timings_.gpu_frame_ms},{"gpu_hair_color_ms",last_timings_.gpu_hair_color_ms},
                {"gpu_tressfx_ms",last_timings_.gpu_tressfx_ms},
                {"path",c.ready?std::string(path.begin(),path.end()):""},{"lifetime","Until next capture or exit"}};
    }
    if (groom_capture_.busy && action!="state") throw std::runtime_error("Wait for capture_state before editing.");
    if (!tailoring_available() || tailoring_) throw std::runtime_error("Open a Studio template or GNM Body and finish other edits.");
    if (action=="view") {
        auto focus=orbit_target_;
        if (j.contains("focus")) {
            const auto& value=j.at("focus");
            if (!value.is_array() || value.size()!=3) throw std::runtime_error("Expected three view coordinates.");
            const auto f=value.get<std::array<float,3>>();
            focus={f[0],f[1],f[2]};
            if (!(glm::length(focus)<5)) throw std::runtime_error("Invalid view focus (metres).");
        }
        const float yaw=j.contains("yaw")?glm::radians(std::clamp(j.at("yaw").get<float>(),-360.F,360.F)):orbit_azimuth_;
        const float pitch=j.contains("pitch")?glm::radians(std::clamp(j.at("pitch").get<float>(),-70.F,76.F)):orbit_elevation_;
        const float distance=std::clamp(j.value("distance",orbit_distance_),groom_?.12F:.35F,4.F);
        if (!groom_ && (j.contains("lighting") || j.contains("light_yaw") || j.contains("panel")))
            throw std::runtime_error("Open Groom for inspector panels and review lights.");
        if (groom_) {
            auto& g=*groom_;
            const bool overlay=j.value("overlay",g.overlay), solo=j.value("solo",g.solo);
            int selected=g.selected;
            if (j.contains("layer")) {
                const auto it=std::ranges::find(g.design.layers,j.at("layer").get<std::string>(),&hair::Layer::id);
                if (it==g.design.layers.end()) throw std::runtime_error("Unknown groom layer.");
                selected=int(it-g.design.layers.begin());
            }
            const int guide=j.value("guide",j.contains("layer")?-1:g.guide);
            if (guide< -1 || guide>1000000) throw std::runtime_error("Invalid guide id.");
            if (guide>=0 && g.result && !std::ranges::any_of(g.result->guides,[&](const auto& item){
                return int(item.layer)==selected && int(item.id)==guide;}))
                throw std::runtime_error("No matching guide in this layer.");
            const auto rig=j.value("lighting",std::string(StudioGroom::lights.at(g.lighting)));
            const auto panel=j.value("panel",std::string(g.simulation_panel?"simulation":"layer"));
            if (panel!="layer" && panel!="simulation") throw std::runtime_error("Unknown Groom panel.");
            const auto choice=std::ranges::find(StudioGroom::lights,rig);
            const float angle=j.value("light_yaw",g.light_yaw);
            if (choice==StudioGroom::lights.end() || !(angle>=-360 && angle<=360))
                throw std::runtime_error("Unknown lighting or invalid light_yaw.");
            const int mode=int(choice-StudioGroom::lights.begin());
            if (g.lighting!=mode || angle!=g.light_yaw) set_groom_lighting(mode,angle);
            if (guide!=g.guide || selected!=g.selected) g.adjustment={};
            g.simulation_panel=panel=="simulation";
            g.selected=selected; g.guide=guide; g.overlay=overlay; g.solo=solo;
        }
        orbit_target_=focus; orbit_azimuth_=yaw; orbit_elevation_=pitch; orbit_distance_=distance;
        update_orbit_camera();
        return {{"focus",xyz(orbit_target_)},{"distance",orbit_distance_},
                {"camera_distance",std::max(.35F,orbit_distance_)},{"vertical_fov",renderer_.vertical_fov_degrees()},
                {"panel",groom_ && groom_->simulation_panel?"simulation":"layer"},
                {"lighting",StudioGroom::lights.at(groom_?groom_->lighting:0)},{"light_yaw",groom_?groom_->light_yaw:0.F},
                {"yaw",glm::degrees(orbit_azimuth_)},{"pitch",glm::degrees(orbit_elevation_)}};
    }
    if (action=="state" && !groom_) {
        const auto current=imported_?hair::body_design(asset_of(*imported_)):package_.wardrobe.hair_design;
        return {{"open",false},{"design",current?hair::describe(*current):Json(nullptr)},
                {"display",display_state(renderer_)}};
    }
    if (action=="open") {
        if (groom_) throw std::runtime_error("Groom already open. Use preset, replace, bake or cancel.");
        StudioGroom g;
        if (j.contains("design")) g.design=hair::read_design(j.at("design"));
        else if (j.contains("preset")) g.design=hair::preset(j.at("preset").get<std::string>());
        else {
            const auto current=imported_?hair::body_design(asset_of(*imported_)):package_.wardrobe.hair_design;
            if (current) g.design=*current;
        }
        g.dirty=j.contains("design") || j.contains("preset");
        g.revision=package_revision_;
        g.was_paused=preview_paused_;
        g.was_bind=bind_pose_override_;
        g.was_quad=four_views_;
        g.original_display=renderer_.hair_render_settings();
        g.auto_fit=!mcp_stdio_enabled_;
        g.overlay=j.value("overlay",true);
        if (four_views_) set_four_views(false);
        for (std::size_t i=0;i<studio_lights_.size();++i) if (auto node=preview_scene_.node(studio_lights_[i])) {
            g.light_positions[i]=node->get().transform.translation;
            g.light_powers[i]=node->get().light.intensity_candela;
        }
        g.initial_ev=renderer_.camera_exposure_offset_ev();
        groom_=std::move(g);
        preview_paused_=bind_pose_override_=true;
        focus_camera_face();
    }
    if (!groom_) throw std::runtime_error("Open Groom first.");
    auto& g=*groom_;
    auto& d=g.design;
    const auto layer=j.value("layer",std::string{});
    const auto it=std::ranges::find(d.layers,layer,&hair::Layer::id);
    const auto n=std::size_t(it-d.layers.begin());
    if (!layer.empty() && it==d.layers.end() && action!="add") throw std::runtime_error("Unknown groom layer.");
    if (action=="cancel") {
        close_groom();
        return {{"cancelled",true}};
    }
    if (action=="display") {
        const auto mode=parse_hair_mode(j.at("mode").get<std::string>());
        if (!mode || j.size()!=(j.contains("fiber_fraction")?3U:2U))
            throw std::runtime_error("Expected display mode mesh, motion or full and optional fiber_fraction.");
        if (j.contains("fiber_fraction") && (!j["fiber_fraction"].is_number() ||
            !(j["fiber_fraction"]>=0 && j["fiber_fraction"]<=1)))
            throw std::runtime_error("fiber_fraction must be a number from 0 to 1.");
        const HairRenderSettings settings{*mode,j.value("fiber_fraction",1.F)};
        if (!renderer_.set_hair_render_settings(settings))
            throw std::runtime_error("Unavailable hair mode. Check NANE_TRESSFX and NANE_TRESSFX_DETAIL.");
        return {{"mode",to_token(settings.mode)},{"fiber_fraction",settings.fiber_fraction},
                {"preview_current",g.review_current}};
    }
    if (action=="preview") {
        const auto stats=review_groom();
        return {{"preview",true},{"published",false},{"metrics",metrics(stats)}};
    }
    if (action=="restore") {
        restore_groom();
        return {{"preview",false},{"published",false}};
    }
    if (action=="remove" || action=="bake") {
        if (package_revision_!=g.revision) throw std::runtime_error("Character changed. Reopen Groom.");
        const bool apply=action=="bake";
        if (apply && d.layers.empty()) throw std::runtime_error("Add a layer or choose a preset first.");
        const auto report=apply_groom(apply?std::optional(d):std::nullopt);
        close_groom();
        return {{"baked",apply},{"dirty",true},{"published",false},{"metrics",metrics(report)}};
    }
    if (action=="replace") g.change(hair::read_design(j.at("design")));
    else if (action=="preset") g.change(hair::preset(j.at("preset").get<std::string>()));
    else if (action=="undo" || action=="redo") {
        auto& from=action=="undo"?g.undo:g.redo;
        auto& to=action=="undo"?g.redo:g.undo;
        if (from.empty()) throw std::runtime_error("Groom history is empty.");
        to.push_back(std::move(d)); d=std::move(from.back()); from.pop_back();
        g.before_drag.reset(); g.result.reset(); g.dirty=true; g.review_current=false;
    } else if (action=="set" || action=="edit" || action=="add" || action=="drop") {
        auto doc=hair::describe(d);
        auto& layers=doc.at("layers");
        if (action=="set") {
            auto& target=layer.empty()?doc:layers.at(n);
            target.update(j.at("settings"));
        } else if (action=="add") {
            auto l=j.at("settings");
            if (!layer.empty()) l["id"]=layer;
            layers.push_back(l);
        } else {
            if (layer.empty()) throw std::runtime_error("Provide a layer id.");
            if (action=="edit") layers.at(n).at("edits").push_back(j.at("edit"));
            else layers.erase(n);
        }
        g.change(hair::read_design(doc));
        if (!layer.empty()) g.selected=int(n);
    } else if (action=="simulate" || action=="inspect") {
        const int page=j.value("start",0), limit=j.value("limit",action=="inspect"?16:0);
        if (page<0 || limit<0 || limit>128) throw std::runtime_error("Use start >= 0 and limit 0..128.");
        if (j.contains("steps") && j["steps"]!=d.steps) {
            auto doc=hair::describe(d);
            doc["steps"]=j["steps"];
            g.change(hair::read_design(doc));
        }
        if (!g.result) fit_groom();
        const auto& sim=*g.result;
        Json counts=Json::object();
        Json guides=Json::array();
        int cursor=0;
        for (const auto& a:sim.guides) {
            const auto& id=d.layers.at(a.layer).id;
            counts[id]=counts.value(id,0)+1;
            if ((!layer.empty() && layer!=id) || (j.contains("guide") && j.at("guide")!=a.id)) continue;
            if (cursor++<page || int(guides.size())>=limit) continue;
            Json points=Json::array();
            for (auto p:a.points) points.push_back(xyz(p));
            constexpr std::array kinds{"lock","tail","weave","tie","knot"};
            guides.push_back({{"layer",id},{"guide",a.id},{"kind",kinds[std::size_t(a.type)]},{"lane",a.lane},
                              {"root_mm",xyz(a.root.point)},{"width_mm",a.width},{"points_mm",std::move(points)}});
        }
        g.overlay=j.value("overlay",g.overlay);
        return {{"counts",counts},{"points",sim.particles},{"matched",cursor},{"guides",guides},
            {"origin_m",xyz(sim.origin)},{"metres_per_unit",sim.mm},{"contacts",sim.contacts},
            {"tressfx_colliders",sim.colliders.size()},
            {"max_step_mm",sim.max_change},{"max_stretch",sim.max_stretch},{"steps",d.steps}};
    } else if (action!="open" && action!="state") throw std::runtime_error("Unknown groom action.");
    g.selected=std::clamp(g.selected,0,std::max(0,int(d.layers.size())-1));
    if (action=="undo" || action=="redo" || action=="drop" || action=="replace" || action=="preset" || action=="add") {
        g.guide=-1;
        g.adjustment={};
    }
    return {{"open",true},{"dirty",g.dirty},{"design",hair::describe(d)},{"simulated",bool(g.result)},
            {"preview",bool(groom_review_)},{"preview_current",g.review_current},{"display",display_state(renderer_)},
            {"can_undo",!g.undo.empty()},{"can_redo",!g.redo.empty()}};
}
} // namespace nane

namespace nane {
void CharacterStudioShell::advance_groom_capture() {
    auto& state=groom_capture_;
    try {
        ++state.frames;
        if (state.frames>240) throw std::runtime_error("Viewport capture timed out.");
        if (!state.requested) {
            // Let preview replacement, descriptor updates and the first streamed
            // textures settle before asking the renderer for one async readback.
            if (state.frames<24 || !preview_available_ || preview_rebuild_requested_ ||
                brush_preview_worker_.pending() || brush_preview_.dirty()) return;
            state.requested=renderer_.request_screenshot();
            return;
        }
        auto frame=renderer_.take_completed_screenshot();
        if (!frame) return;
        if (!*frame) throw std::runtime_error(frame->error);
        auto w=frame->width,h=frame->height;
        if (!w || !h || w>32768 || h>32768 || frame->rgba.size()!=std::size_t(w)*h*4)
            throw std::runtime_error("Invalid viewport capture size.");
        if (!state.panel) {
            const auto x=std::uint32_t(std::clamp(state.min.x,0.F,float(w)));
            const auto y=std::uint32_t(std::clamp(state.min.y,0.F,float(h)));
            const auto right=std::uint32_t(std::clamp(state.max.x,0.F,float(w)));
            const auto bottom=std::uint32_t(std::clamp(state.max.y,0.F,float(h)));
            if (x>=right || y>=bottom) throw std::runtime_error("Viewport is hidden.");
            const auto stride=std::size_t(right-x)*4;
            for (auto row=y;row<bottom;++row)
                std::memmove(frame->rgba.data()+(row-y)*stride,
                             frame->rgba.data()+(std::size_t(row)*w+x)*4,stride);
            w=right-x; h=bottom-y;
            frame->rgba.resize(std::size_t(w)*h*4);
        }
        auto png=encode_png_rgba(frame->rgba,w,h);
        if (!png) throw std::runtime_error(png.error);
        std::ofstream out(state.workspace.dir/"view.png",std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.bytes.data()),std::streamsize(png.bytes.size()));
        out.close();
        if (!out) throw std::runtime_error("Failed to write preview PNG.");
        state.ready=true;
    } catch (const std::exception& e) { state.error=e.what(); }
    state.busy=false;
}
} // namespace nane
