#include "tailoring.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::tailoring {
namespace {
using Weights=std::array<float,max_skeleton_bones>;
void accumulate(Weights& w,const CookedSkinVertex& v,float factor) {
    for (Id k=0;k<4;++k) w.at(v.joints[k])+=v.weights[k]*factor;
}
CookedSkinVertex pack(Weights& w,Id joint=0,float weight=0) {
    CookedSkinVertex v;
    Id n=0;
    if (weight>0) {
        v.joints[0]=std::uint16_t(joint);
        v.weights[0]=weight;
        n=1;
    }
    float sum=0;
    for (Id j=n;j<4;++j) {
        auto it=std::max_element(w.begin(),w.end());
        v.joints[j]=std::uint16_t(it-w.begin());
        v.weights[j]=*it;
        sum+=*it;
        *it=0;
    }
    if (sum>0) {
        for (Id k=n;k<4;++k) v.weights[k]*=(1-weight)/sum;
    } else v.weights[0]=1;
    for (Id k=1;k<4;++k) for (Id j=k;j>0 && v.weights[j]>v.weights[j-1];--j) {
        std::swap(v.weights[j],v.weights[j-1]);
        std::swap(v.joints[j],v.joints[j-1]);
    }
    return v;
}
} // namespace

float influence(const CookedSkinVertex& v,Id joint) noexcept {
    float sum=0;
    for (Id i=0;i<4;++i) if (v.joints[i]==joint) sum+=v.weights[i];
    return sum;
}
CookedSkinVertex interpolate_skin(const Skin& skin,Triangle t,V3 bary) {
    Weights w{};
    for (Id j=0;j<3;++j) accumulate(w,skin.at(t[j]),bary[j]);
    return pack(w);
}
void WeightBrush::build(const Sheet& sheet) {
    const auto size=sheet.points.size();
    links_.clear();
    links_.resize(size);
    previous_.resize(size);
    distance_.resize(size);
    heap_.clear();
    heap_.reserve(6*sheet.faces.size()+1);
    for (auto face:sheet.faces) for (Id j=0;j<3;++j) {
        const auto a=sheet.points.at(face[j]),b=sheet.points.at(face[(j+1)%3]);
        const float length=glm::length(a.local-b.local);
        if (a.weld==b.weld) continue;
        links_.at(a.weld).push_back({length,b.weld});
        links_.at(b.weld).push_back({length,a.weld});
    }
    for (auto& links:links_) {
        std::ranges::sort(links,[](auto a,auto b){
            return a.end!=b.end?a.end<b.end:a.length<b.length;
        });
        links.erase(std::unique(links.begin(),links.end(),[](auto a,auto b){return a.end==b.end;}),links.end());
    }
}
void WeightBrush::apply(const Sheet& s,Skin& skin,const CookedSkeletonAsset& rig,Id point,Id joint,Id mode,
                        float radius,float strength,float target) {
    if (point>=s.points.size() || skin.size()!=s.points.size() || links_.size()!=skin.size() ||
        mode>=brushes.size() || joint>=rig.bones.size() || rig.bones.size()>max_skeleton_bones ||
        !((radius==0 || radius>=.001f) && radius<=.5f && strength>=0 && strength<=1 && target>=0 && target<=1))
        throw std::runtime_error("Invalid weight brush, joint or point.");
    if (!strength) return;
    previous_=skin;
    std::fill(distance_.begin(),distance_.end(),radius);
    const auto first=s.points[point].weld;
    distance_[first]=0;
    heap_.clear();
    heap_.push_back({0,first});
    const auto farther=[](auto a,auto b){return a.length>b.length;};
    while (!heap_.empty()) {
        std::pop_heap(heap_.begin(),heap_.end(),farther);
        const auto [d,i]=heap_.back();
        heap_.pop_back();
        if (d>distance_[i]) continue;
        for (const auto [length,v]:links_[i]) {
            if (d+length>=distance_[v]) continue;
            distance_[v]=d+length;
            heap_.push_back({d+length,v});
            std::push_heap(heap_.begin(),heap_.end(),farther);
        }
        // A zero-radius edit targets exactly one sewn vertex and its UV copies.
        const auto factor=radius==0?strength:strength*(1-glm::smoothstep(0.f,radius,d));
        Weights w{};
        if (mode==3 && !links_[i].empty()) {
            accumulate(w,previous_[i],1-factor);
            for (const auto& edge:links_[i]) accumulate(w,previous_[edge.end],factor/float(links_[i].size()));
            skin[i]=pack(w);
            continue;
        }
        accumulate(w,previous_[i],1);
        const float old=w[joint];
        const float value=mode==0?glm::mix(old,target,factor):glm::clamp(old+(mode==1?factor:-factor),0.f,1.f);
        if (std::abs(old-value)<1.e-7f) continue;
        w[joint]=0;
        if (old>=.999999f && value<1) {
            // Borrow other influences from the neighbourhood first. A fully
            // rigid patch has none, so give the remainder to the parent.
            for (const auto& edge:links_[i]) accumulate(w,previous_[edge.end],1);
            w[joint]=0;
            if (*std::max_element(w.begin(),w.end())==0 && rig.bones.size()>1) {
                const auto parent=rig.bones[joint].parent_index;
                w.at(parent>=0?Id(parent):joint==0?1U:0U)=1;
            }
        }
        skin[i]=pack(w,joint,value);
    }
    for (Id i=0;i<skin.size();++i) skin[i]=skin[s.points[i].weld];
}
} // namespace nane::tailoring
