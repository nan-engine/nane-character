#include "tailoring.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace nane::tailoring {
namespace {
using Motion=std::span<const glm::mat4>;
using Driver=std::vector<V3>;

Driver angles(const CookedSkeletonAsset& rig,Motion pose) {
    if (pose.size()!=rig.bones.size() || pose.size()>max_skeleton_bones)
        throw std::runtime_error("The drape and the target skeleton have different bone counts.");
    Driver result(pose.size());
    for (Id i=0;i<pose.size();++i) {
        const auto parent=rig.bones[i].parent_index;
        if (parent<0) continue;
        if (Id(parent)>=pose.size()) throw std::runtime_error("Invalid parent in a cloth driver.");
        // Use relative rotation vectors. Locomotion, world yaw, clip names
        // and root-level scalar morph channels cannot drive a fold.
        const auto base=glm::mat3(pose[parent]);
        if (!(std::abs(glm::determinant(base))>1.e-8f))
            throw std::runtime_error("Collapsed bone in cloth pose.");
        auto q=glm::normalize(glm::quat_cast(glm::inverse(base)*glm::mat3(pose[i])));
        if (q.w<0) q=-q;
        const V3 axis(q.x,q.y,q.z);
        const float length=glm::length(axis);
        if (!std::isfinite(length)) throw std::runtime_error("Non-finite cloth pose.");
        if (length>1.e-6f) result[i]=axis*(2.f*std::atan2(length,q.w)/length);
    }
    return result;
}

float distance2(const Driver& a,const Driver& b) {
    float d=0;
    for (Id i=0;i<a.size();++i) d+=glm::dot(a[i]-b[i],a[i]-b[i]);
    return d;
}

V3 half3(V3 v) {
    return {glm::unpackHalf1x16(glm::packHalf1x16(v.x)),
            glm::unpackHalf1x16(glm::packHalf1x16(v.y)),
            glm::unpackHalf1x16(glm::packHalf1x16(v.z))};
}
} // namespace

void save_drape(Drapes& drapes,const CookedSkeletonAsset& rig,const Sheet& sheet,Motion motion,
                const std::string& label,float time_seconds,std::span<const FoldTurn> turns) {
    const auto driver=angles(rig,motion);
    if (distance2(driver,Driver(driver.size()))<1.e-7f)
        throw std::runtime_error("Bend a joint before capturing a drape. Bind already has a fitted shape.");
    const auto replaced=std::ranges::find_if(drapes,[&](const auto& sample) {
        return distance2(driver,angles(rig,sample->motion))<1.e-7f;
    });
    if (replaced==drapes.end() && drapes.size()>=max_drapes)
        throw std::runtime_error("Remove an old pose first. A garment holds up to 16 drapes.");
    if (sheet.positions.empty() || sheet.positions.size()!=sheet.gauge.size() || label.empty() || label.size()>512)
        throw std::runtime_error("Invalid cloth capture.");
    if (!(time_seconds==-1.f || (time_seconds>=0 && time_seconds<=600.f)))
        throw std::runtime_error("Invalid clip capture time.");
    auto sample=std::make_shared<DrapeSample>();
    sample->label=label;
    sample->turns.assign(turns.begin(),turns.end());
    sample->time_seconds=time_seconds;
    sample->motion.assign(motion.begin(),motion.end());
    sample->points.reserve(sheet.positions.size());
    for (Id i=0;i<sheet.positions.size();++i)
        sample->points.push_back({sheet.positions[i],sheet.gauge[i],sheet.loft.empty()?0.f:sheet.loft.at(i)});
    if (replaced==drapes.end()) drapes.push_back(std::move(sample));
    else *replaced=std::move(sample);
}

PoseMix drape_mix(const Drapes& samples,const CookedSkeletonAsset& rig,Motion motion) {
    PoseMix weights{};
    if (samples.empty() || motion.empty()) return weights;
    const Id n=Id(samples.size());
    if (n>max_drapes) throw std::runtime_error("Too many drape samples.");
    auto pose=angles(rig,motion);
    std::array<Driver,max_drapes+1> drivers;
    for (Id i=0;i<n;++i) drivers[i]=angles(rig,samples[i]->motion);
    drivers[n].resize(pose.size()); // bind is always a zero-delta driver
    for (Id j=0;j<pose.size();++j) {
        bool used=false;
        for (Id i=0;i<n;++i) used|=glm::dot(drivers[i][j],drivers[i][j])>1.e-7f;
        if (!used) pose[j]={};
    }
    // Connect nearby poses only. In particular a new sample between
    // two old ones splits that segment instead of being averaged away.
    float distance[max_drapes+1][max_drapes+1]{};
    for (Id i=0;i<=n;++i) {
        if (distance2(pose,drivers[i])<1.e-8f) {
            if (i<n) weights[i]=1;
            return weights;
        }
        for (Id j=0;j<i;++j) distance[i][j]=distance[j][i]=distance2(drivers[i],drivers[j]);
    }
    float sum=0,nearest=std::numeric_limits<float>::max();
    for (Id i=0;i<n;++i) for (Id j=i+1;j<=n;++j) {
        const float length2=distance[i][j];
        if (length2<1.e-8f) continue;
        bool split=false;
        for (Id k=0;k<=n;++k)
            if (distance[i][k]+distance[j][k]<length2-1.e-6f) {split=true;break;}
        if (split) continue;
        float along=0;
        for (Id k=0;k<pose.size();++k)
            along+=glm::dot(pose[k]-drivers[i][k],drivers[j][k]-drivers[i][k]);
        const float t=std::clamp(along/length2,0.f,1.f);
        float d=0;
        for (Id k=0;k<pose.size();++k) {
            const auto v=pose[k]-glm::mix(drivers[i][k],drivers[j][k],t);
            d+=glm::dot(v,v);
        }
        nearest=std::min(nearest,d);
        const float score=1.f/((d+1.e-8f)*(d+1.e-8f));
        weights[i]+=score*(1-t);
        if (j<n) weights[j]+=score*t;
        sum+=score;
    }
    // Off the measured paths, smoothly fall back to ordinary weights.
    if (sum>0) {
        const float fade=1-glm::smoothstep(.16f,.95f,nearest);
        for (float& w:weights) w*=fade/sum;
    }
    return weights;
}

namespace {
ClothShell captured_shell(const Garment& g,const DrapeSample& sample) {
    auto posed=g.sheet;
    const auto n=posed.points.size();
    if (sample.points.size()!=n || g.skin.size()!=n || posed.positions.size()!=n)
        throw std::runtime_error("The cut has changed since this drape was captured.");
    posed.gauge.resize(n);
    posed.loft.resize(n);
    for (Id i=0;i<n;++i) {
        const auto& point=sample.points[i];
        posed.positions[i]=point.position;
        posed.gauge[i]=point.gauge;
        posed.loft[i]=point.loft;
    }
    ClothShell target;
    target.build(g.pattern,posed);
    target.turn(posed,sample.turns);
    return target;
}

glm::mat3 linear_part(const CookedSkinVertex& skin,Motion motion) {
    glm::mat3 result(0);
    for (Id k=0;k<4;++k) if (skin.weights[k]>0) {
        if (skin.joints[k]>=motion.size()) throw std::runtime_error("Invalid joint in cloth transition.");
        result+=glm::mat3(motion[skin.joints[k]])*skin.weights[k];
    }
    return result;
}
} // namespace

// A linear blend between valid shells can put an exterior corner on
// the wrong side of an adjacent lining triangle. At an intermediate
// capture, turn only those fibres. Work in the current corner's skin
// frame so a rigid rotation of the whole garment induces no extra bend.
std::vector<FoldTurn> Simulation::guide_folds(const Garment& g) {
    const Id count=Id(sheet_.points.size());
    const auto mix=drape_mix(g.drapes,body_.rig,motion_);
    const auto& now=shell_.positions;
    struct Plane {Id point; V3 normal; float minimum;};
    std::vector<Plane> constraints;
    std::vector<V3> directions(count);
    for (Id i=0;i<count;++i) directions[i]=-shell_.normals[count+i];
    float bind=1.f;
    for (float w:mix) bind-=w;
    // Only a sampled segment has a well-defined pair of endpoints.
    // Far from it the driver fades to bind and a turn could be ambiguous.
    if (std::ranges::count_if(mix,[](float w){return w>=.01f;})+int(bind>=.01f)>2) return {};
    for (Id other=0;other<=g.drapes.size();++other) {
        const bool rest=other==g.drapes.size();
        if ((rest?bind:mix.at(other))<.01f) continue;
        ClothShell neighbour;
        if (rest) neighbour.build(g.pattern,g.sheet);
        else neighbour=captured_shell(g,*g.drapes[other]);
        const auto& next=neighbour.positions;
        std::vector<glm::mat3> basis(count);
        for (Id i=0;i<count;++i) {
            const auto& skin=g.skin.at(i);
            const auto from=rest?glm::mat3(1):linear_part(skin,g.drapes[other]->motion);
            basis[i]=std::abs(glm::determinant(from))>1.e-5f?
                linear_part(skin,motion_)*glm::inverse(from):glm::mat3(0);
        }
        for (auto face:sheet_.faces) for (Id corner=0;corner<3;++corner) {
            const Id i=sheet_.points[face[corner]].weld;
            const Id a=count+i,b=count+face[(corner+1)%3],c=count+face[(corner+2)%3];
            const float length=shell_.fitted_depth(sheet_,i);
            const auto offset=basis[i]*(next[i]-next[a]);
            const auto u=basis[i]*(next[b]-next[a]),v=basis[i]*(next[c]-next[a]);
            // The destination is fixed. Divide the required separation
            // by the current key's contribution to get a local half-space.
            for (int step=0;step<12;++step) {
                const float t=float(step)/12.f;
                const auto n=glm::cross(glm::mix(now[b]-now[a],u,t),glm::mix(now[c]-now[a],v,t));
                const float area=glm::length(n);
                if (area<1.e-11f) continue;
                const auto axis=n/area;
                const float reserve=std::min(.000009f,.04f*glm::mix(length,glm::length(offset),t));
                const float minimum=(reserve-t*glm::dot(axis,offset))/((1.f-t)*length);
                if (glm::dot(directions[i],axis)<minimum+.64f)
                    constraints.push_back({i,axis,minimum});
            }
        }
    }
    for (int pass=0;pass<10;++pass) {
        bool changed=false;
        for (const auto& [point,n,minimum]:constraints) {
            auto& d=directions[point];
            const float gap=minimum-glm::dot(d,n);
            if (gap<1.e-5f) continue;
            const auto proposed=d+n*gap;
            if (glm::length(proposed)<1.e-6f) continue;
            const auto adjusted=glm::normalize(proposed);
            if (glm::dot(adjusted,-shell_.normals[count+point])<.81f) continue;
            d=adjusted;
            changed=true;
        }
        if (!changed) break;
    }
    std::vector<FoldTurn> turns;
    for (Id i=0;i<count;++i) if (sheet_.points[i].weld==i &&
            glm::length(directions[i]+shell_.normals[count+i])>.0001f)
        turns.push_back({i,directions[i]});
    if (!turns.empty()) {
        shell_.turn(sheet_,turns);
        const auto check=inspect();
        if (check.shell_body_faces || check.shell_support_faces || check.shell_crossings) {
            shell_.update(sheet_);
            turns.clear();
        }
    }
    return turns;
}

std::vector<ShapeDelta> drape_delta(const Garment& g,const ClothShell& bind,const DrapeSample& sample) {
    const auto target=captured_shell(g,sample);
    if (bind.positions.size()!=target.positions.size() || bind.source!=target.source)
        throw std::runtime_error("Mismatched drape topology.");
    std::vector<ShapeDelta> result(bind.positions.size());
    for (Id k=0;k<result.size();++k) {
        const auto& skin=g.skin[bind.source[k]];
        glm::mat4 skinning(0);
        for (Id j=0;j<4;++j) if (skin.weights[j]>0)
            skinning+=skin.weights[j]*sample.motion.at(skin.joints[j]);
        // NMR1 adds the correction *before* linear skinning. Invert the
        // blended matrix, not each separate bone. Normals take its transpose.
        const glm::mat3 linear(skinning);
        const auto error=target.positions[k]-V3(skinning*glm::vec4(bind.positions[k],1));
        const auto transposed=glm::transpose(linear);
        const auto delta=std::abs(glm::determinant(linear))>1.e-5f?glm::inverse(linear)*error:
            glm::inverse(transposed*linear+glm::mat3(1.e-5f))*(transposed*error);
        const auto normal=transposed*target.normals[k];
        if (!(glm::length(delta)<3.f) || !(glm::length(normal)>1.e-6f))
            throw std::runtime_error("This pose collapses a weighted joint. Adjust the weights before baking.");
        // Opposite sides of a compressed fold can be only 50 microns
        // apart. One half-float ULP can exceed that. Store a second NMR1
        // position plane with the rounding residual under the same driver.
        const auto first=half3(delta);
        result[k]={first,half3(glm::normalize(normal)-bind.normals[k]),half3(delta-first)};
    }
    return result;
}

void apply_drapes(ClothShell& shell,const Garment& garment,const PoseMix& mix) {
    if (std::ranges::none_of(mix,[](float w){return w>0;})) return;
    const auto bind=shell;
    for (Id i=0;i<garment.drapes.size();++i) if (mix.at(i)>0) {
        const auto delta=drape_delta(garment,bind,*garment.drapes[i]);
        for (Id j=0;j<delta.size();++j) {
            shell.positions[j]+=mix[i]*delta[j].position;
            shell.positions[j]+=mix[i]*delta[j].remainder;
            shell.normals[j]+=mix[i]*delta[j].normal;
        }
    }
}
} // namespace nane::tailoring
