#include "tailoring.hpp"

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::tailoring {
namespace {
// Transfer a drawing between two sets of measurement contours. Match
// original corners and points added on an edge exactly. Interior cuts and
// off-contour edits follow the displacement of the surrounding edges.
V2 transfer(V2 x,const Ring& from,const Ring& to) {
    V2 displacement{};
    float sum=0;
    for (std::size_t i=0;i<from.size();++i) {
        if (x==from[i]) return to[i];
        const auto j=(i+1)%from.size();
        const auto edge=from[j]-from[i];
        const float t=std::clamp(glm::dot(x-from[i],edge)/std::max(1.e-14f,glm::dot(edge,edge)),0.f,1.f);
        const auto d=x-glm::mix(from[i],from[j],t);
        const auto move=glm::mix(to[i]-from[i],to[j]-from[j],t);
        const float dist2=glm::dot(d,d);
        if (dist2<1.e-14f) return x+move;
        const float weight=1/dist2;
        displacement+=weight*move;
        sum+=weight;
    }
    return x+displacement/sum;
}

void grade_panel(Panel& panel,const Panel& from,const Panel& to,std::span<Pin> pins,Id index,bool manual) {
    if (from.rings.front().size()!=to.rings.front().size() ||
            from.guides.size()!=to.guides.size() || panel.guides.size()!=from.guides.size())
        throw std::runtime_error("The measurement contours changed. Use Shift + Open for height scaling.");
    const auto map=[&](V2 x){return transfer(x,from.rings.front(),to.rings.front());};
    if (manual) for (auto& pin:pins) if (pin.panel==index) {
        pin.target-=panel.place(pin.local);
        pin.local=map(pin.local);
    }
    for (auto& loop:panel.rings) for (auto& v:loop) v=map(v);
    panel.origin=to.origin+(panel.origin-from.origin);
    panel.hoop=std::max(0.f,to.hoop+(panel.hoop-from.hoop));
    panel.wrap=std::max(0.f,to.wrap+(panel.wrap-from.wrap));
    for (std::size_t j=0;j<panel.guides.size();++j) {
        auto& g=panel.guides[j];
        const auto& a=from.guides[j];
        const auto& b=to.guides[j];
        g.y=b.y+(g.y-a.y);
        g.left=b.left+(g.left-a.left);
        g.right=b.right+(g.right-a.right);
        for (std::size_t k=0;k<g.arc.size();++k) g.arc[k]=b.arc[k]+(g.arc[k]-a.arc[k]);
    }
    if (manual) for (auto& pin:pins) if (pin.panel==index)
        pin.target+=panel.place(pin.local);
    if (panel.name==from.name) panel.name=to.name;
}
} // namespace

static Pattern reference(const Pattern& p,const Body& b) {
    return *p.block>=first_accessory?accessory(b,*p.block,p.dimensions):draft(b,*p.block);
}

nlohmann::json portable_pattern(const Pattern& p,const Body& body) {
    // The baked outfit never needs a second drawing. Only the portable
    // document carries reference measurements, without the source avatar.
    auto doc=pattern_json(p);
    if (p.block) doc["reference"]=pattern_json(reference(p,body));
    return doc;
}

Pattern fit_pattern(const nlohmann::json& doc,const Body& body,bool grade) {
    auto p=read_pattern(doc);
    resize(p,body.height);
    if (!grade || !p.block || !doc.contains("reference")) return p;
    auto base=read_pattern(doc.at("reference"));
    auto target=reference(p,body);
    if (base.block!=p.block) throw std::runtime_error("Incompatible reference block.");
    resize(base,body.height);
    const bool same_layout=std::ranges::equal(base.panels,target.panels,[](const Panel& a,const Panel& b) {
        return a.guides.size()==b.guides.size() && a.rings.front().size()==b.rings.front().size();
    });
    if (!same_layout) {
        // A newer draft can have more gores or sections. Only regenerate
        // unedited contours. Never discard a manual cut, seam or placement.
        auto compare=base;
        compare.footwear=target.footwear=p.footwear;
        compare.spacing=target.spacing=p.spacing;
        if (p.panels.size()==base.panels.size() && base.panels.size()==target.panels.size()) {
            for (Id i=0;i<p.panels.size();++i) {
                auto& from=compare.panels[i];
                auto& to=target.panels[i];
                const auto& edited=p.panels[i];
                if (edited.name!=from.name || from.name!=to.name) continue;
                if (edited.thread!=from.thread) to.thread=from.thread=edited.thread;
                to.fabric=from.fabric=edited.fabric;
            }
        }
        if (pattern_json(compare)!=pattern_json(p))
            throw std::runtime_error("The reference cut changed. Use Shift + Open to preserve manual edits.");
        validate(target);
        return target;
    }
    if (pattern_json(base)==pattern_json(target)) return p;
    const bool manual=!std::ranges::equal(p.pins,base.pins,[](const Pin& a,const Pin& b) {
        return a.panel==b.panel && a.local==b.local && a.target==b.target;
    }) || p.panels.size()!=base.panels.size() ||
        !std::ranges::equal(p.panels,base.panels,{},&Panel::name,&Panel::name);
    for (Id i=0;i<p.panels.size();++i) {
        auto& panel=p.panels[i];
        const auto found=std::ranges::find(base.panels,panel.name,&Panel::name);
        if (found==base.panels.end()) continue; // A new freehand panel has no measurements.
        grade_panel(panel,*found,target.panels[found-base.panels.begin()],p.pins,i,manual);
    }
    if (!manual) p.pins=std::move(target.pins);
    validate(p);
    return p;
}

Pattern resize_accessory(const Pattern& p,const Body& b,const Dimensions& d) {
    if (!p.block || measures(*p.block).empty()) throw std::runtime_error("Choose a measured accessory.");
    auto next=p;
    next.dimensions=d;
    auto doc=pattern_json(next);
    doc["reference"]=pattern_json(reference(p,b));
    return fit_pattern(doc,b);
}
} // namespace nane::tailoring
