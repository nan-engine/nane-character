#include "tailoring.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace nane::tailoring {
namespace {
using Json=nlohmann::json;
using Path=std::filesystem::path;

struct Palette {
    std::vector<std::uint8_t> data;
    struct Header {Id magic,prefix,count,first;} header{};
    void read() {
        if (data.size()<sizeof(header)) throw std::runtime_error("No exported shape palette.");
        std::memcpy(&header,data.data(),sizeof(header));
        if (header.magic!=0x31524d4eU || header.count>max_skeleton_bones ||
            data.size()!=sizeof(header)+12ULL*header.prefix*header.count)
            throw std::runtime_error("Invalid pose palette.");
    }
    V3 skin(Id i,const CookedModelAsset& mesh,const SkeletonPose& pose) const {
        // Follow model_skinning.comp with only the runtime buffers. No
        // fitting samples, inverse solves or Studio driver evaluation here.
        const auto& v=mesh.vertices.at(i);
        V3 p(v.position[0],v.position[1],v.position[2]);
        if (i<header.prefix) for (Id k=0;k<header.count;++k) {
            const float weight=pose.skin_matrices.at(header.first+k)[3].x;
            if (!weight) continue;
            std::array<std::uint16_t,3> h{};
            const auto start=sizeof(header)+12ULL*(k*header.prefix+i);
            std::memcpy(h.data(),data.data()+start,sizeof(h));
            p+=weight*V3(glm::unpackHalf1x16(h[0]),glm::unpackHalf1x16(h[1]),glm::unpackHalf1x16(h[2]));
        }
        const auto& w=mesh.skin_vertices.at(i);
        glm::mat4 matrix(0);
        for (Id j=0;j<4;++j) matrix+=w.weights[j]*pose.skin_matrices.at(w.joints[j]);
        return V3(matrix*glm::vec4(p,1));
    }
};
} // namespace

// Inspect the cooked exterior, lining and rims with the editor's original
// full-body collider. The editable file supplies topology and landmarks only.
struct PlaybackCheck {
    static Json frame(const Body& bind,const Outfit& garments,const CookedModelAsset& runtime,
                      const Palette& palette,const SkeletonPose& pose) {
        const auto motion=pose.active_skin_matrices().first(bind.bones);
        std::array<std::vector<V3>,slots.size()> surfaces;
        Json result=Json::array();
        for (Id slot:fitting_order) {
            const auto* garment=find(garments,slot);
            if (!garment) continue;
            const auto& g=*garment;
            const auto part=std::ranges::find_if(runtime.submeshes,[&](const auto& p){return p.name==names[slot];});
            if (part==runtime.submeshes.end()) throw std::runtime_error("Missing garment in runtime mesh.");
            Pattern active;
            Simulation sim;
            sim.pose(bind,g,garments,clip_pose,1,false,active,motion,0,true);
            auto& shell=sim.shell_;
            GarmentDetails details;
            ClothShell rest;
            if (has_details(g.pattern)) {
                rest.build(g.pattern,g.sheet);
                details=garment_details(g.pattern,g.sheet,rest,g.skin);
            }
            if (part->index_count!=(shell.faces.size()+details.faces.size())*3) throw std::runtime_error("Shell index count mismatch.");
            const auto offset=runtime.indices.at(part->first_index)-shell.faces.front()[0];
            auto cursor=part->first_index;
            for (auto tri:shell.faces) for (Id k:tri) if (runtime.indices.at(cursor++)!=offset+k)
                throw std::runtime_error("Shell draw order changed.");
            const auto shift=V3(sim.motion_[0][3]-motion[0][3]);
            const auto first=offset+Id(shell.positions.size());
            for (auto tri:details.faces) for (Id k:tri) if (runtime.indices.at(cursor++)!=first+k)
                throw std::runtime_error("Trim draw order changed.");
            for (Id i=0;i<details.vertices.size();++i) {
                const auto& v=details.vertices[i];
                const auto q=palette.skin(first+i,runtime,pose)+shift;
                const auto expected=v.surface==TrimSurface::fringe?
                    shell.positions[v.source]+deform(v.p-rest.positions[v.source],v.skin,sim.motion_,0):
                    deform(v.p,v.skin,sim.motion_);
                if (!(glm::length(q-expected)<.0001f))
                    throw std::runtime_error("Detached trim in saved pose.");
            }
            const Id n=Id(sim.sheet_.points.size());
            float worst=0,seam=0,sum_error=0;
            for (Id i=0;i<shell.positions.size();++i) {
                const auto p=palette.skin(offset+i,runtime,pose)+shift;
                const auto d=glm::length(p-shell.positions[i]);
                if (!std::isfinite(d)) throw std::runtime_error("Non-finite animated position.");
                worst=std::max(worst,d);
                sum_error+=d*d;
                shell.positions[i]=p;
            }
            auto& outer=surfaces[slot];
            outer.assign(shell.positions.begin(),shell.positions.begin()+n);
            for (Id i=0;i<n;++i) {
                const auto root=sim.sheet_.points[i].weld;
                sim.sheet_.positions[i]=shell.positions[n+i];
                for (Id j:{0U,n}) seam=std::max(seam,glm::length(shell.positions[i+j]-shell.positions[root+j]));
            }
            if (seam>1.e-6f) throw std::runtime_error("A seam split in the exported animation.");
            Id k=0;
            for (const auto& layer:garments) if (below(layer.pattern.slot,slot))
                for (auto p:surfaces.at(layer.pattern.slot)) sim.support_.vertices.at(k++).p=p;
            if (k!=sim.layer_points_) throw std::runtime_error("Missing lower layer.");
            if (k) sim.support_collider_.refit(sim.support_);
            sim.measure_strain();
            const auto r=sim.inspect();
            result.push_back({{"slot",slot},{"max_error_mm",1000*worst},{"seam_mm",1000*seam},
                {"rms_mm",1000*std::sqrt(sum_error/float(shell.positions.size()))},
                {"depth_mm",r.depth_mm},{"under_depth_mm",r.under_depth_mm},{"body",r.shell_body_faces},
                {"support",r.shell_support_faces},{"pairs",r.shell_pairs},{"p95",r.p95_strain},{"peak",r.peak.ratio}});
        }
        return result;
    }
};

void check_playback(const char* editable_path,const char* game_path,int rate) {
    if (rate<1 || rate>60) throw std::runtime_error("Use a frame rate from 1 to 60.");
    const Path editable=editable_path,game=game_path;
    auto original=load_cooked_model_asset(editable.parent_path(),editable.filename());
    if (!original) throw std::runtime_error(original.error().message);
    const auto bind=fitting_body(editable,original.value());
    const auto garments=load_gnm_outfit(editable,bind.bones);
    Palette palette;
    auto loaded=load_model_with_morphs(game.parent_path(),game.filename(),{},palette.data);
    if (!loaded) throw std::runtime_error(loaded.error().message);
    const auto& runtime=loaded.value();
    if (runtime.skeleton.bones.size()<bind.bones || garments.empty() || runtime.animations.empty())
        throw std::runtime_error("Expected a dressed character and a clip on the same rig.");
    for (Id i=0;i<bind.bones;++i) if (runtime.skeleton.bones[i].name!=bind.rig.bones[i].name)
        throw std::runtime_error("Unexpected joint order in exported clip.");
    palette.read();
    for (const auto& clip:runtime.animations) {
        const int frames=int(std::ceil(clip.duration_seconds*float(rate)));
        for (int frame=0;frame<=frames;++frame) {
            const float time=clip.duration_seconds*float(frame)/float(frames);
            SkeletonPose pose;
            sample_animation_clip(runtime.skeleton,clip,time,false,pose);
            compute_skinning_matrices(runtime.skeleton,pose);
            auto layers=PlaybackCheck::frame(bind,garments,runtime,palette,pose);
            std::cout<<Json{{"clip",clip.name},{"time",time},{"layers",std::move(layers)}}.dump()<<std::endl;
        }
    }
}
} // namespace nane::tailoring
