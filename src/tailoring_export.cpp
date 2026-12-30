#include "tailoring_export.hpp"
#include "character_package.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace nane::tailoring {
namespace {
bool same_drivers(const Drapes& a,const Drapes& b) {
    if (a.size()!=b.size()) return false;
    for (Id i=0;i<a.size();++i) if (a[i]->motion!=b[i]->motion) return false;
    return true;
}
std::string channel(Id bone) {return "morph:Tailor_"+std::to_string(bone);}
struct Header {Id magic{0x31524d4eU},prefix{},count{},first{};};
static_assert(sizeof(Header)==16);
constexpr Id stride=12;
constexpr std::size_t max_morph_bytes=96ULL<<20; // Nane cooked model reader

void write_delta(std::uint8_t* dest,V3 p,V3 n) {
    const std::array values{glm::packHalf1x16(p.x),glm::packHalf1x16(p.y),glm::packHalf1x16(p.z),
                            glm::packHalf1x16(n.x),glm::packHalf1x16(n.y),glm::packHalf1x16(n.z)};
    static_assert(sizeof(values)==stride);
    std::memcpy(dest,values.data(),stride);
}
} // namespace

void DrapeBake::prepare(CharacterMeshBuildResult& mesh,std::vector<std::uint8_t>& morphs,const Outfit& outfit) {
    groups_.clear();
    if (std::ranges::none_of(outfit,[](const auto& g){return !g.drapes.empty();})) return;
    if (mesh.skeleton.bones.size()>max_skeleton_bones || mesh.skin_vertices.size()!=mesh.vertices.size())
        throw std::runtime_error("Invalid target for cloth shapes.");
    Header previous;
    previous.first=Id(mesh.skeleton.bones.size());
    if (!morphs.empty()) {
        if (morphs.size()<sizeof(Header)) throw std::runtime_error("Missing face morph header.");
        std::memcpy(&previous,morphs.data(),sizeof(Header));
        if (previous.magic!=Header{}.magic || previous.first>mesh.skeleton.bones.size() ||
            previous.count!=mesh.skeleton.bones.size()-previous.first || previous.prefix>mesh.vertices.size() ||
            sizeof(Header)+std::size_t(previous.prefix)*stride*previous.count!=morphs.size())
            throw std::runtime_error("Cloth needs contiguous morph controls at the end of this skeleton.");
    }
    Header next=previous;
    std::array<Id,slots.size()> first{};
    std::array<Id,slots.size()> base{};
    std::array<std::vector<Id>,slots.size()> attachments;
    for (const auto& g:outfit) if (!g.drapes.empty()) {
        const Id slot=g.pattern.slot;
        const auto part=std::ranges::find(mesh.submeshes,names.at(slot),&CharacterSubmeshBuild::name);
        ClothShell shell;
        shell.build(g.pattern,g.sheet);
        const auto trim=garment_details(g.pattern,g.sheet,shell,g.skin);
        const auto count=shell.positions.size()+trim.vertices.size();
        if (part==mesh.submeshes.end() || part->index_count!=3*(shell.faces.size()+trim.faces.size()) ||
            part->first_index>mesh.indices.size() || part->index_count>mesh.indices.size()-part->first_index)
            throw std::runtime_error("The published garment does not match its pattern. Bake again.");
        // Verify the actual final vertex order after head and groom insertions.
        auto offset=part->first_index;
        const auto start=mesh.indices.at(offset)-shell.faces.front()[0];
        if (start>mesh.vertices.size() || count>mesh.vertices.size()-start ||
            count>UINT32_MAX-start || start<previous.prefix)
            throw std::runtime_error("Invalid cloth range in the published mesh.");
        for (const auto& t:shell.faces) for (Id i:t)
            if (mesh.indices[offset++]!=start+i) throw std::runtime_error("Cloth topology changed during baking.");
        for (const auto& t:trim.faces) for (Id i:t)
            if (mesh.indices[offset++]!=start+shell.positions.size()+i)
                throw std::runtime_error("Trim topology changed during baking.");
        attachments[slot].reserve(trim.vertices.size());
        for (const auto& v:trim.vertices) attachments[slot].push_back(v.source);
        for (Id i=0;i<count;++i) {
            auto expected=i<shell.positions.size()?g.skin.at(shell.source[i]):trim.vertices[i-shell.positions.size()].skin;
            auto actual=mesh.skin_vertices[start+i];
            // Skin I/O clears unused joint IDs and renormalizes nonzero
            // weights on each round trip. Compare the resulting influences.
            sanitize_skin_vertex(expected,Id(mesh.skeleton.bones.size()));
            sanitize_skin_vertex(actual,Id(mesh.skeleton.bones.size()));
            for (Id k=0;k<4;++k) if (actual.joints[k]!=expected.joints[k] ||
                std::abs(actual.weights[k]-expected.weights[k])>1.e-6f)
                throw std::runtime_error("Animated cloth and its recipe have different weights.");
        }
        base[slot]=start;
        next.prefix=std::max(next.prefix,start+Id(count));
        auto group=std::ranges::find_if(groups_,[&](const auto& x){return same_drivers(x.samples,g.drapes);});
        if (group!=groups_.end()) first[slot]=group->first;
        else {
            first[slot]=next.first+next.count;
            groups_.push_back({g.drapes,first[slot]});
            next.count+=2*Id(g.drapes.size());
        }
    }
    if (next.count>max_skeleton_bones-next.first)
        throw std::runtime_error("Cloth poses exceed the 256 bone palette. Remove some captures.");
    if (next.prefix>(max_morph_bytes-sizeof(Header))/(stride*next.count))
        throw std::runtime_error("Cloth and face shapes exceed 96 MiB. Use fewer captures or a coarser cut.");
    const auto drivers=groups_.front().samples.front()->motion.size();
    if (!drivers || drivers>mesh.skeleton.bones.size())
        throw std::runtime_error("This skeleton cannot play the captured drapes.");
    rig_=mesh.skeleton;
    rig_.bones.resize(drivers);
    for (const auto& group:groups_) for (const auto& d:group.samples)
        if (d->motion.size()!=drivers) throw std::runtime_error("Garments use different source skeletons.");
    const auto plane=std::size_t(next.prefix)*stride;
    std::vector<std::uint8_t> data(sizeof(Header)+plane*next.count);
    std::memcpy(data.data(),&next,sizeof(Header));
    for (Id i=0;i<previous.count;++i) {
        const auto bytes=std::size_t(previous.prefix)*stride;
        std::memcpy(data.data()+sizeof(Header)+plane*i,morphs.data()+sizeof(Header)+bytes*i,bytes);
    }
    for (const auto& g:outfit) if (!g.drapes.empty()) {
        ClothShell shell;
        shell.build(g.pattern,g.sheet);
        const Id slot=g.pattern.slot;
        for (Id i=0;i<g.drapes.size();++i) {
            const auto shape=drape_delta(g,shell,*g.drapes[i]);
            const auto offset=sizeof(Header)+plane*(first[slot]+2*i-next.first)+std::size_t(base[slot])*stride;
            for (Id j=0;j<shape.size()+attachments[slot].size();++j) {
                const auto& v=shape.at(j<shape.size()?j:attachments[slot][j-shape.size()]);
                write_delta(data.data()+offset+j*stride,v.position,v.normal);
                write_delta(data.data()+offset+plane+j*stride,v.remainder,{});
            }
        }
    }
    for (Id i=next.first+previous.count;i<next.first+next.count;++i) {
        SkeletonBone control;
        control.name=channel(i);
        if (mesh.skeleton.find_bone_index(control.name)>=0) throw std::runtime_error("Duplicate cloth morph name.");
        mesh.skeleton.bones.push_back(std::move(control));
    }
    morphs=std::move(data);
}

void DrapeBake::drive(AnimationClip& clip) const {
    if (empty()) return;
    if (!(clip.duration_seconds>0 && clip.duration_seconds<=600.f))
        throw std::runtime_error("Invalid clip duration for cloth tracks.");
    // Rebind a temporary copy. The original tracks, events and root motion
    // survive unchanged, including any controls outside the mannequin rig.
    auto source=clip;
    for (auto& track:source.tracks) {
        if (!track.bone_name.empty()) track.bone_index=rig_.find_bone_index(track.bone_name);
    }
    std::erase_if(source.tracks,[&](const auto& t){
        return t.bone_index<0 || Id(t.bone_index)>=rig_.bones.size();
    });
    const auto frames=Id(std::ceil(clip.duration_seconds*60.f));
    // A capture can fall between regular keys. At the exact pose the
    // authored shape must not be attenuated by two neighbouring samples.
    std::vector<float> times;
    times.reserve(frames+1+max_drapes*groups_.size());
    for (Id i=0;i<=frames;++i) times.push_back(clip.duration_seconds*(float(i)/float(frames)));
    for (const auto& group:groups_) for (const auto& d:group.samples)
        if (d->time_seconds>0 && d->time_seconds<clip.duration_seconds) times.push_back(d->time_seconds);
    std::ranges::sort(times);
    times.erase(std::unique(times.begin(),times.end()),times.end());
    const auto track_start=clip.tracks.size();
    for (const auto& group:groups_) for (Id i=0;i<group.samples.size()*2;++i) {
        const auto index=group.first+i;
        auto& track=clip.tracks.emplace_back();
        track.bone_name=channel(index);
        track.bone_index=int(index);
        track.translations.reserve(times.size());
    }
    for (float t:times) {
        SkeletonPose pose;
        sample_animation_clip(rig_,source,t,false,pose);
        compute_skinning_matrices(rig_,pose);
        auto dest=track_start;
        for (const auto& group:groups_) {
            const auto mix=drape_mix(group.samples,rig_,pose.active_skin_matrices());
            for (Id k=0;k<group.samples.size();++k) for (int part=0;part<2;++part)
                clip.tracks[dest++].translations.push_back({t,V3(mix[k],0,0)});
        }
    }
}

std::vector<AnimationClip> DrapeBake::tests() const {
    std::vector<AnimationClip> result;
    std::vector<std::shared_ptr<const DrapeSample>> seen;
    for (const auto& group:groups_) for (const auto& sample:group.samples) {
        if (std::ranges::any_of(seen,[&](const auto& d){return d->motion==sample->motion;})) continue;
        seen.push_back(sample);
        auto& clip=result.emplace_back();
        clip.name="Tailor "+std::to_string(result.size())+" - "+sample->label.substr(0,128);
        clip.duration_seconds=2.f;
        clip.ticks_per_second=60.f;
        clip.looping=true;
        std::vector<glm::mat4> global(rig_.bones.size());
        for (Id i=0;i<rig_.bones.size();++i) {
            const auto& bone=rig_.bones[i];
            if (bone.name.starts_with("morph:")) continue;
            // Convert the captured skinning palette back to parent-local TRS.
            global[i]=sample->motion[i]*glm::inverse(bone.inverse_bind_matrix);
            if (bone.parent_index>=int(i)) throw std::runtime_error("Unordered target skeleton.");
            const auto local=bone.parent_index<0?global[i]:glm::inverse(global[bone.parent_index])*global[i];
            const V3 p(local[3]);
            const V3 scale{glm::length(V3(local[0])),glm::length(V3(local[1])),glm::length(V3(local[2]))};
            if (!(scale.x>1.e-7f && scale.y>1.e-7f && scale.z>1.e-7f))
                throw std::runtime_error("Collapsed bone in a test pose.");
            const auto q=glm::normalize(glm::quat_cast(glm::mat3(V3(local[0])/scale.x,V3(local[1])/scale.y,V3(local[2])/scale.z)));
            auto& track=clip.tracks.emplace_back();
            track.bone_name=bone.name;
            track.bone_index=int(i);
            track.translations={{0,bone.local_bind_translation},{1,p},{2,bone.local_bind_translation}};
            track.rotations={{0,bone.local_bind_rotation},{1,q},{2,bone.local_bind_rotation}};
            track.scales={{0,bone.local_bind_scale},{1,scale},{2,bone.local_bind_scale}};
        }
    }
    return result;
}
} // namespace nane::tailoring
