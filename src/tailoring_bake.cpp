#include "tailoring_atlas.hpp"
#include "character_wardrobe.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <map>

namespace nane::tailoring {
PanelTile atlas_tile(const Pattern& p,Id piece,bool inside) {
    V2 lo(4),hi(-4);
    for (auto v:p.panels[piece].rings[0]) {lo=glm::min(lo,v);hi=glm::max(hi,v);}
    Id count=Id(p.panels.size()),index=piece;
    for (Id i=0;i<p.panels.size();++i) if (p.panels[i].fabric.lined()) {
        if (inside && i==piece) index=count;
        ++count;
    }
    const Id columns=Id(std::ceil(std::sqrt(float(count))));
    const V2 span=V2(has_footwear(p)?1-shoe_strip:1.f,1)/V2(float(columns),float((count+columns-1)/columns));
    return {lo,hi,(V2(float(index%columns),float(index/columns))+.016f)*span,span*.968f};
}
namespace {
V3 unit(V3 v,V3 fallback) {
    return glm::dot(v,v)>1.e-18f ? glm::normalize(v):fallback;
}
std::uint8_t byte(float x) {return std::uint8_t(std::round(255.f*std::clamp(x,0.f,1.f)));}
float grain(Id x,Id y) {
    Id r=x*19260817U+y*3432918353U;
    r=(r^(r>>16))*2246822519U;
    return float((r^(r>>13))&255U)/255.f-.5f;
}
// Vary the dye along the yarn in flat-pattern space. Sampling the atlas
// coordinates here would change the weave when a lining is added.
float dye(V2 p) {
    const auto cell=glm::floor(p);
    const auto x=Id(int(cell.x)),y=Id(int(cell.y));
    const auto t=glm::smoothstep(V2(0),V2(1),p-cell);
    return glm::mix(glm::mix(grain(x,y),grain(x+1,y),t.x),
                    glm::mix(grain(x,y+1),grain(x+1,y+1),t.x),t.y);
}
} // namespace

WardrobeSlotMesh mesh(const Garment& g,float height) {
    WardrobeSlotMesh result;
    result.material=make_wardrobe_preset_material(OutfitMaterialPreset::cloth_linen,{1,1,1});
    const auto& s=g.sheet;
    ClothShell shell;
    shell.build(g.pattern,s);
    const Id n=Id(s.points.size());
    std::vector<V3> tangents(n);
    for (auto [a,b,c]:s.faces) {
        const auto u=shell.positions[b]-shell.positions[a],v=shell.positions[c]-shell.positions[a];
        const auto du=s.points[b].local-s.points[a].local,dv=s.points[c].local-s.points[a].local;
        const auto tangent=(u*dv.y-v*du.y)*glm::sign(du.x*dv.y-dv.x*du.y);
        for (Id i:{a,b,c}) tangents[i]+=tangent;
    }
    std::array<PanelTile,max_panels> outside{},inside{};
    for (Id i=0;i<g.pattern.panels.size();++i) {
        outside[i]=atlas_tile(g.pattern,i);
        inside[i]=atlas_tile(g.pattern,i,true);
    }
    result.vertices.reserve(shell.positions.size());
    result.skin_vertices.reserve(shell.positions.size());
    result.indices.reserve(shell.faces.size()*3);
    for (Id j=0;j<shell.positions.size();++j) {
        const Id i=shell.source[j];
        const auto& v=s.points[i];
        const auto& piece=g.pattern.panels[v.panel];
        const auto p=shell.positions[j]*(height/g.pattern.height);
        const auto normal=shell.normals[j];
        const bool inner=j>=n && j<2*n;
        const bool border=j>=2*n;
        const auto& atlas=(inner || (border && piece.fabric.fill>0))?inside:outside;
        auto uv=atlas[v.panel].uv(v.local);
        auto tangent=tangents[i];
        if (border) {
            const auto k=j-(j-2*n)%4;
            tangent=shell.positions[k+1]-shell.positions[k];
            const auto a=uv-atlas[v.panel].uv(s.points[shell.source[k+1-(j-k)%2]].local);
            if (j-k>=2 && glm::dot(a,a)>1.e-14f)
                uv+=glm::normalize(V2(a.y,-a.x))*(j==k+2?.002f:-.002f);
        }
        const auto fallback=unit(glm::cross(normal,std::abs(normal.y)<.9f?V3{0,1,0}:V3{0,0,1}),{1,0,0});
        const auto t=unit(tangent-glm::dot(normal,tangent)*normal,fallback);
        const float sign=(piece.back!=inner && !border)?-1.f:1.f;
        result.vertices.push_back({{p.x,p.y,p.z},{normal.x,normal.y,normal.z},{uv.x,uv.y},{t.x,t.y,t.z,sign}});
        result.skin_vertices.push_back(g.skin[i]);
    }
    for (auto t:shell.faces) result.indices.insert(result.indices.end(),t.begin(),t.end());
    const auto details=garment_details(g.pattern,s,shell,g.skin);
    const auto first=Id(result.vertices.size());
    for (const auto& v:details.vertices) {
        const auto p=v.p*(height/g.pattern.height);
        result.vertices.push_back({{p.x,p.y,p.z},{v.n.x,v.n.y,v.n.z},{v.uv.x,v.uv.y},{v.t.x,v.t.y,v.t.z,v.sign}});
        result.skin_vertices.push_back(v.skin);
    }
    for (auto face:details.faces) for (auto i:face) result.indices.push_back(first+i);
    return result;
}

V3 swatch(const Fabric& f,V2 local) {
    const auto q=glm::fract(local/f.repeat);
    const auto pattern=local*(.12f/f.repeat);
    V3 c=f.color;
    switch (f.weave) {
    case 1: {
        // Thin irregular warp streaks, longer variations in the indigo
        // uptake, and the light weft showing at the diagonal crossings.
        const float warp=dye(pattern*V2(350.f,32.f));
        const float wash=dye(pattern*V2(26.f,18.f));
        const float weft=dye(pattern*V2(54.f,470.f));
        const float diagonal=std::sin((pattern.x+pattern.y*.74f)*1850.f+2*warp);
        const float light=(.5f+.5f*diagonal)*(.55f+weft);
        c*=.96f+.155f*warp+.145f*wash+.06f*weft;
        c+=glm::sqrt(f.color)*(.052f*light);
        break;
    }
    case 2: c*=.965f+.035f*std::sin(pattern.x*770.f); break;
    case 3: c*=.97f+.025f*std::sin((pattern.x-pattern.y*2.f)*345.f); break;
    case 4:
        if (q.x<.27f) c*=.63f;
        if (q.y<.27f) c*=.63f;
        if (std::abs(q.x-.48f)<.016f || std::abs(q.y-.48f)<.016f) c=glm::mix(c,V3(.95f,.78f,.51f),.72f);
        break;
    case 5: {
        const Id x=std::min(max_tile-1,Id(q.x*max_tile)), y=std::min(max_tile-1,Id((1-q.y)*max_tile));
        const auto k=(y*max_tile+x)*3;
        c*=V3(f.print[k],f.print[k+1],f.print[k+2])/255.f;
        break;
    }
    case 6: {
        const auto x=std::abs(q.x-.5f), y=std::abs(q.y-.5f);
        const float diamond=std::abs(.64f*x+y-.275f);
        const float filigree=std::abs(y-.13f-.064f*std::cos(q.x*12.566371f));
        const float thread=std::min({diamond,filigree,std::abs(y-.404f),std::abs(y-.45f)});
        const auto gold=V3(.90f,.735f,.44f)*(.95f+.05f*std::sin(q.x*196));
        c=glm::mix(c,gold,std::clamp(1.5f-56.f*thread,0.f,1.f));
        break;
    }
    case 7: {
        const auto stripe=[&](float t) {
            const float d=std::abs(t-.5f);
            auto yarn=f.color;
            if (d>.245f) yarn=glm::mix(yarn,V3(.044f,.091f,.092f),.76f);
            if (d>.353f && d<.419f) yarn*=.53f;
            if (d<.022f || std::abs(d-.2f)<.008f) yarn=V3(.724f,.617f,.451f);
            if (std::abs(d-.123f)<.015f || std::abs(d-.081f)<.007f) yarn*=.49f;
            return yarn;
        };
        const float twill=.5f+.19f*std::sin(2480*(pattern.x+pattern.y));
        c=glm::mix(stripe(q.x),stripe(q.y),twill);
        c*=1+.23f*dye(pattern*V2(377,511))+.11f*dye(pattern*V2(613,117));
        break;
    }
    default: break;
    }
    return c;
}
namespace {
// Decorative seam lines and trims are measured on the flat cut and baked
// into the same UV atlas as the cloth. They add no runtime draw calls.
V3 detailing(const Panel& piece,const PanelTile& rect,V2 p,float scale,float aa,V3 color,float& metal) {
    if (!piece.finish) return color;
    float left=rect.lo.x,right=rect.hi.x;
    if (!piece.guides.empty()) {
        const auto& g=piece.guides;
        Id i=1;
        while (i+1<g.size() && p.y<g[i].y) ++i;
        const float t=std::clamp((p.y-g[i-1].y)/(g[i].y-g[i-1].y),0.f,1.f);
        left=glm::mix(g[i-1].left,g[i].left,t);
        right=glm::mix(g[i-1].right,g[i].right,t);
    }
    const float x=(p.x-left)/scale,y=(rect.hi.y-p.y)/scale,w=(right-left)/scale;
    const float bottom=(p.y-rect.lo.y)/scale;
    const float u=x/std::max(.001f,w);
    const float t=(p.y-rect.lo.y)/(rect.hi.y-rect.lo.y);
    const auto tint=piece.fabric.color,thread=piece.thread;
    const auto ink=V3(.074f,.102f,.116f);
    const auto cover=[&](float d,float r){return std::clamp(.5f+(r-std::abs(d))/aa,0.f,1.f);};
    const auto paint=[&](V3 c,float m) {color=glm::mix(color,c,m);};
    const auto stitch=[&](float d,float along) {
        const float dot=std::abs(std::remainder(along,.007f));
        paint(thread,cover(d,.00135f)*(.34f+.54f*cover(dot,.0023f)));
    };
    const auto rivet=[&](float a,float b,float radius) {
        const float r=std::hypot(a,b);
        const float fac=cover(r,radius);
        paint(ink,cover(r,radius+.0017f));
        paint(thread*(.89f-.27f*b/radius),fac);
        metal=std::max(metal,fac*.82f);
    };
    const auto zip=[&](float d,float along) {
        const float chain=std::abs(std::remainder(along,.006f));
        paint(ink,cover(d,.0095f));
        const float teeth=cover(d,.004f)*cover(chain,.0019f);
        paint(V3(.73f,.69f,.587f),teeth);
        metal=std::max(metal,teeth*.76f);
        paint(tint*.62f,cover(std::abs(d)-.012f,.0018f));
    };
    const auto cuff_rib=[&](float h) {
        if (bottom>h+.003f) return;
        const float band=std::clamp(.5f+(h-bottom)/aa,0.f,1.f);
        paint(V3(.096f,.149f,.178f)*(.91f+.12f*std::sin(p.x*1155)),band);
        stitch(bottom-h+.0025f,x);
    };
    if (piece.finish==1 || piece.finish==2) {
        const auto bell=[](float d){return std::exp(-d*d);};
        const float fade=bell((u-.52f)*3.5f)*(.72f*bell((t-.71f)*5.f)+.45f*bell((t-.40f)*8.f));
        const float wrinkle=(.5f+.5f*std::sin(y*285+std::sin(x*63)+x*42));
        const float wear=wrinkle*bell((t-.83f)*23.f)*bell(u*4.8f);
        color+=V3(.074f,.095f,.119f)*(fade+wear*.67f);
        color*=.92f+.08f*glm::smoothstep(.002f,.014f,std::min(x,w-x));
        if (piece.finish==1 && y<.22f) {
            // Curved pocket mouth, two rivets and the fly.
            const float a=(w-x)/.123f;
            const float arc=y-.102f*(1-a*a);
            if (a>=0 && a<1.04f) {
                if (arc<0) color*=.82f;
                paint(tint*.5f,cover(arc,.003f));
                stitch(arc-.005f,x);stitch(arc-.011f,x);
                rivet(w-x-.014f,y-.106f,.0045f);
                rivet(w-x-.121f,y-.012f,.0045f);
            }
            if (!piece.back && y<.163f) {
                const auto fly=x-.032f+.032f*glm::smoothstep(.12f,.163f,y);
                paint(tint*.63f,cover(fly,.0027f));
                stitch(fly-.005f,y);
            }
        }
        if (piece.finish==2 && y<.30f) {
            const float a=std::abs(x-.51f*w),b=y-.061f+.021f*(u-.5f);
            stitch(b+.014f,x);
            stitch(b+.02f,x);
            const float border=std::max({a-.076f+.052f*b,-b,b-.161f+.32f*a});
            if (border<0) {
                color*=.82f;
                stitch(b-.013f,x);
                stitch(b-.078f+.014f*std::cos(43*a),x);
            }
            paint(tint*.54f,cover(border,.0034f));
            stitch(border+.005f,a+b);
            stitch(border+.011f,a+b);
            rivet(a-.066f,b-.01f,.004f);
        }
    } else if (piece.finish==3 || piece.finish==4) {
        const float distance=std::abs(u-.5f);
        const float loop=std::min(std::abs(distance-.226f),std::abs(distance-.442f))*w;
        if (loop<.014f) {
            paint(tint*.42f,cover(loop,.014f));
            paint(tint*1.46f,cover(loop,.01f));
            stitch(loop-.007f,y);
        }
        if (piece.finish==3) rivet(x-.5f*w,y-.0215f,.009f);
        else if (u>.59f && u<.748f && t>.14f && t<.86f) {
            color=V3(.566f,.32f,.139f);
            stitch(y-.009f,x);
        }
    } else if (piece.finish==5 || piece.finish==6) {
        cuff_rib(.042f);
        const auto shoulder=y-(.176f+.033f*u);
        if (shoulder<0) color*=.88f;
        paint(ink,cover(shoulder,.0035f)*.74f);
        stitch(shoulder-.005f,x);
        if (piece.finish==5 && y>.132f) {
            const float center=p.x/scale;
            zip(center,y);
            if (y>.153f && y<.197f) {
                paint(ink,cover(center,.008f));
                paint(thread,cover(center,.005f));
                rivet(center,y-.185f,.003f);
            }
            const V2 a{center-.108f,bottom-.083f};
            const V2 line{.087f,.133f};
            const float along=std::clamp(glm::dot(a,line)/glm::dot(line,line),0.f,1.f);
            const float d=glm::length(a-along*line);
            paint(tint*.55f,cover(d,.017f));
            if (d<.011f) zip(d,bottom);
            rivet(center-.195f,bottom-.216f,.005f);
            if (!piece.back && y>.247f && y<.278f && center>.092f && center<.159f) {
                paint(ink,.95f);
                const float mark=std::abs(center-.125f)+1.5f*std::abs(y-.262f);
                paint(thread,cover(mark-.014f,.002f));
            }
        } else if (piece.finish==6 && y<.207f && y>.176f+.033f*u) color*=.72f;
    } else if (piece.finish==7) cuff_rib(.052f);
    else if (piece.finish==8) {
        paint(ink,cover(x,.022f));
        stitch(x-.019f,y);
        rivet(x-.012f,bottom-.038f,.006f);
    } else if (piece.finish==9 && piece.hand) {
        // Work in wrist coordinates so the reinforcement stays in place
        // when the fingers or cuff are shortened.
        const float palm=-p.y/scale,across=p.x/scale;
        const float knuckle=palm-.081f+4.f*across*across;
        const float grain=dye(p*215.f);
        color*=.98f+.16f*grain+.09f*dye(p*44.f);
        color*=1-.36f*glm::smoothstep(.13f,.136f,palm);
        color*=1-.25f*cover(knuckle,.010f);
        const float dots=glm::smoothstep(.09f,.25f,glm::fract(across/.0048f));
        paint(thread,cover(std::abs(knuckle)-.009f,.00078f)*.69f*dots);
        const auto dart=std::abs(std::remainder(across*(1.05f-2*palm),.015f));
        if (std::abs(across)<.026f && palm>.019f && knuckle<-.013f) {
            color*=1-.37f*cover(dart,.0016f);
            paint(thread*.79f,cover(dart-.0022f,.00065f)*.54f);
        }
        color*=1-.36f*cover(palm-.011f,.006f);
        paint(thread,cover(palm-.015f,.0009f)*dots*.77f);
    } else if (piece.finish==9) {
        const float run=piece.forepart?u:1-u;
        // Pigment wears off the peaks of creases and the edges that rub
        // against the ground. Keep the instep darker under the facings.
        const float mottling=dye(p*32.f)+.62f*dye(p*83.f)+.47f*dye(p*240.f);
        const float pores=dye(p*784.f);
        const float heel=piece.forepart?0:glm::smoothstep(.08f,.82f,run);
        const float toe=piece.forepart?glm::smoothstep(.38f,.95f,run):0;
        const float abrasion=1-glm::smoothstep(.0f,.024f,bottom+.008f*mottling);
        const float scuff=glm::smoothstep(.18f,.62f,mottling+.25f*pores);
        const float flex=glm::smoothstep(.032f,.084f,bottom)*(1-glm::smoothstep(.104f,.139f,bottom));
        const float lines=std::abs(std::sin(172*bottom+5*run+2.1f*std::sin(10*u)+1.9f*mottling));
        const float wrinkle=(1-glm::smoothstep(.08f,.46f,lines))*flex;
        color*=.92f+.27f*mottling+.11f*pores+.12f*glm::smoothstep(.0f,.046f,y);
        color*=1-.22f*wrinkle;
        color*=.71f+.29f*glm::smoothstep(.0f,.008f,bottom);
        const float wear=(.2f+.46f*abrasion+.27f*toe+.12f*heel)*scuff;
        color=glm::mix(color,glm::sqrt(tint)*V3(1,.90f,.81f),wear);
        // The heel counter stops at the waist, leaving an uninterrupted
        // toe box. Two rows of lockstitch follow the sweeping quarter.
        const auto seam=[&](float d,float along,float inside) {
            const float pitch=glm::smoothstep(.12f,.27f,glm::fract(along/.0048f));
            color*=1-.53f*cover(d,.0012f);
            color*=1-.12f*(1-glm::smoothstep(-.001f,.008f,d*inside));
            for (float bias:{.0035f,.0066f})
                paint(thread*.94f,cover(d*inside+bias,.00073f)*(.26f+.68f*pitch));
        };
        if (!piece.forepart) {
            seam(bottom+.006f-.073f*glm::smoothstep(0.f,.87f,run),x,-1.f);
            seam(x-.014f,y,1.f);
        } else {
            // Concave lower end of the eyestay, curving back to the welt.
            const float edge=glm::smoothstep(.0f,.097f,bottom);
            const float a=x-glm::mix(.017f,std::max(.023f,w-.033f),edge);
            seam(a,y+.43f*x,1.f);
            if (y<.09f) color*=.74f+.26f*glm::smoothstep(.014f,.042f,w-x);
        }
    } else if (piece.finish==10) {
        const float contact=piece.guides.size()>2?(rect.hi.y-piece.guides[2].y)/scale:.027f;
        const float layer=contact*.43f;
        color*=1.3f-.54f*glm::smoothstep(layer-.001f,layer+.001f,y);
        paint(tint*.45f,cover(y-layer,.0012f));
        paint(tint*1.6f,cover(y-layer+.0025f,.0008f));
    } else if (piece.finish==11) {
        const float rib=std::remainder(p.x/scale,.0075f);
        const float ply=std::sin(1570*y+1140*std::abs(rib));
        const float heather=dye(p*V2(465,202))+.51f*dye(p*V2(141,65));
        color*=1.08f+.16f*ply+.31f*heather-.4f*cover(rib,.0012f);
        color*=.87f+.13f*glm::smoothstep(.0f,.006f,std::min(y,bottom));
    } else if (piece.finish==12) {
        const float clump=dye(p*112.f)+.75f*dye(p*293.f);
        const float fibre=dye(p*V2(1000,340)+V2(clump,0));
        color*=.98f+.37f*clump+.38f*fibre;
        color*=.79f+.21f*glm::smoothstep(.0f,.007f,std::min(y,bottom));
    } else if (piece.finish==13) {
        const auto side=std::min(x,w-x);
        color*=.97f+.27f*dye(p*62.f)+.15f*dye(p*457.f);
        color*=.53f+.47f*glm::smoothstep(.0f,.0026f,side);
        const float st=glm::smoothstep(.10f,.28f,glm::fract(y/.0049f));
        paint(tint*1.63f,cover(side-.0045f,.00084f)*st);
    } else if (piece.finish==14) {
        color*=.94f+.22f*dye(p*201.f);
        const float st=glm::smoothstep(.10f,.24f,glm::fract(y/.0042f));
        paint(thread,cover(std::min(x,w-x)-.002f,.00054f)*st*.72f);
        rivet(x-.5f*w,y-.011f,.0047f);
        rivet(x-.5f*w,bottom-.0105f,.0043f);
        paint(tint*.28f,cover(std::hypot(x-.5f*w,bottom-.0105f),.0024f));
    }
    return color;
}
void finish_edges(BakedPbrTextureSet& out,const Pattern& p,Id i,const PanelTile& tile) {
    const auto& panel=p.panels[i];
    if (!panel.topstitch && panel.binding<=0) return;
    const float size=float(out.width);
    // A narrow line of thread must not cover the entire side wall when
    // the outer textile turns around a wide strip of insulation.
    const float lip=1-.94f*glm::smoothstep(.003f,.016f,panel.fabric.fill);
    const V2 pixel=(tile.hi-tile.lo)/(tile.size*size);
    const float aa=.62f*std::max(pixel.x,pixel.y);
    const auto bound=[size](V2 uv){return glm::ivec2(glm::clamp(glm::round(uv*size),V2(0),V2(size)));};
    const auto gutter=tile.size*(.016f/.968f);
    const V2 lo=tile.local(tile.origin-gutter), hi=tile.local(tile.origin+tile.size+gutter);
    // Only visit texels in the strip around each edge. Distances and the
    // stitch interval stay in pattern metres regardless of atlas packing.
    for (Id r=0;r<panel.rings.size();++r) for (Id k=0;k<panel.rings[r].size();++k) {
        const Edge edge{i,r,k};
        const bool sewn=std::ranges::any_of(p.seams,[&](const Seam& s){return s.a==edge || s.b==edge;});
        // Leave the middle of the vamp continuous below the tongue.
        if (panel.forepart && !panel.sole && !r && k && k<panel.guides.size()) continue;
        const float width=sewn?(panel.topstitch?.0055f:0.f):panel.binding;
        if (width<=0) continue;
        const auto [a,b]=ends(p,edge);
        const auto dir=glm::normalize(b-a);
        const auto start=bound(tile.uv(glm::max(lo,glm::min(a,b)-V2(width+aa))));
        const auto stop=bound(tile.uv(glm::min(hi,glm::max(a,b)+V2(width+aa))));
        const float length=glm::length(b-a);
        for (int y=start.y;y<stop.y;++y) for (int x=start.x;x<stop.x;++x) {
            const auto v=tile.local(V2(float(x)+.5f,float(y)+.5f)/size)-a;
            const float offset=glm::clamp(glm::dot(v,dir),0.f,length);
            const float d=glm::length(v-offset*dir);
            if (d>=width+aa) continue;
            const float t=d/width;
            const float coverage=glm::clamp(.5f+.5f*(width-d)/aa,0.f,1.f);
            const auto stitch=std::abs(std::remainder(offset,.008f))<.0027f;
            const auto st=std::abs(t-.67f);
            const float mask=sewn?(stitch && st<.16f?.87f:.0f):
                (t<.25f?lip:(t>.65f && t<.78f) || (stitch && std::abs(t-.51f)<.033f)?1.f:.16f);
            const Id n=((out.width-1-Id(y))*out.width+Id(x))*4;
            const float light=.92f+.08f*std::sin(offset*995.f);
            for (Id c=0;c<3;++c) {
                const float old=out.base_color_rgba[n+c]/255.f;
                const float base=sewn?old:panel.fabric.color[c]*.53f;
                out.base_color_rgba[n+c]=byte(glm::mix(old,glm::mix(base,panel.thread[c]*light,mask),coverage));
            }
            if (!out.metallic_roughness_rgba.empty() && mask>.5f) {
                out.metallic_roughness_rgba[n+1]=byte(.44f);
                out.metallic_roughness_rgba[n+2]=byte(.25f);
            }
        }
    }
}
BakedPbrTextureSet make_atlas(const Pattern& p,Id resolution,bool pbr) {
    const Id size=std::clamp(resolution,64U,2048U);
    BakedPbrTextureSet out;
    out.target=static_cast<CharacterPaintTarget>(4+p.slot);
    out.slot_name=names.at(p.slot);
    out.width=out.height=size;
    out.base_color_rgba.resize(size*size*4,255);
    if (pbr) {
        out.normal_rgba.resize(size*size*4,255);
        out.metallic_roughness_rgba.resize(size*size*4,255);
    }
    const auto bound=[size](float t){return Id(std::clamp(std::round(t*float(size)),0.f,float(size)));};
    const auto paint_panel=[&](Id i,bool inside) {
        const auto& panel=p.panels[i];
        const auto& f=panel.fabric;
        const auto t=atlas_tile(p,i,inside);
        const auto gutter=t.size*(.016f/.968f);
        const auto a=t.origin-gutter,b=t.origin+t.size+gutter;
        for (Id y=bound(1-b.y);y<bound(1-a.y);++y) for (Id x=bound(a.x);x<bound(b.x);++x) {
            const auto v=t.local({(x+.5f)/size,1-(y+.5f)/size});
            const bool diagonal=!inside && (f.weave==1 || f.weave==3);
            const float thread=diagonal?grain(x,y):
                pbr?std::sin(2.3f*x)*std::cos(2.7f*y)+.74f*grain(x,y):0;
            float metal=0;
            const auto pixel=(t.hi-t.lo)/(t.size*float(size));
            auto c=inside?f.lining_color:detailing(panel,t,v,p.height/1.78f,std::max(pixel.x,pixel.y),swatch(f,v),metal);
            if (f.quilt && f.fill) {
                const float valley=1-quilt_profile(f,v);
                const auto y_dist=std::abs(v.y-std::round(v.y/f.quilt)*f.quilt);
                const float groove=1-glm::smoothstep(.00055f,.001f+pixel.y,y_dist);
                const float stitch=glm::smoothstep(.12f,.3f,glm::fract(v.x/.006f));
                c*=1-.23f*valley-groove*(.45f-.31f*stitch);
            }
            c*=1+.045f*thread;
            const Id k=(y*size+x)*4;
            for (int j=0;j<3;++j) out.base_color_rgba[k+j]=byte(c[j]);
            if (!pbr) continue;
            V2 slope(.105f*thread,.11f*std::cos(2.3f*x)*std::sin(2.7f*y));
            if (!inside && (panel.finish==11 || panel.finish==12 || panel.finish==13 ||
                             (panel.finish==9 && !panel.hand))) {
                const V2 fibre=V2(grain(x,y),grain(y,x));
                slope=fibre*(panel.finish==12?.89f:.36f);
                if (panel.finish==11) {
                    const auto q=v*(1.78f/p.height);
                    const float rib=std::remainder(q.x,.0075f);
                    const float knit=std::cos(-1570*q.y+1140*std::abs(rib));
                    slope+=V2(-.41f*std::sin(837.76f*q.x)-.12f*glm::sign(rib)*knit,.19f*knit);
                }
            } else if (diagonal) {
                const V2 wave=f.weave==1?V2(1,.74f)*1850.f:V2(1,-2)*345.f;
                const auto rate=wave*(.12f/f.repeat);
                const float amplitude=.095f*(1-glm::smoothstep(1.3f,3.2f,glm::length(rate*pixel)));
                slope=V2(.15f*thread,.09f*grain(y,x))+glm::normalize(rate)*(amplitude*std::cos(glm::dot(rate,v)));
            }
            const auto n=glm::normalize(V3(slope,1));
            for (int j=0;j<3;++j) out.normal_rgba[k+j]=byte(.5f+.5f*n[j]);
            out.metallic_roughness_rgba[k]=byte(.964f+.032f*thread);
            out.metallic_roughness_rgba[k+1]=byte(glm::mix(inside?.64f:f.roughness,.32f,metal)+.065f*thread);
            out.metallic_roughness_rgba[k+2]=byte(metal);
        }
        if (!inside) finish_edges(out,p,i,t);
    };
    for (Id i=0;i<p.panels.size();++i) {
        paint_panel(i,false);
        if (p.panels[i].fabric.lined()) paint_panel(i,true);
    }
    if (has_footwear(p)) {
        const auto& f=p.footwear;
        const auto quarter=std::ranges::find_if(p.panels,[](const Panel& q){return q.forepart && !q.sole;});
        const auto leather=quarter==p.panels.end()?V3(.3f):quarter->fabric.color;
        const auto thread=quarter==p.panels.end()?V3(.6f):quarter->thread;
        for (Id y=0;y<size;++y) for (Id x=bound(1-shoe_strip);x<size;++x) {
            const float u=(((x+.5f)/size-1)/shoe_strip+.94f)/.88f;
            const float band=(1-(y+.5f)/size)*float(TrimSurface::count);
            const float v=(glm::fract(band)-.06f)/.88f;
            auto c=leather;
            const auto noise=grain(x,y);
            float rough=.57f,metal=0,ao=1.f;
            V2 bump(.18f*noise,.18f*grain(y,x));
            switch (TrimSurface(Id(band))) {
            case TrimSurface::cord: {
                const float pick=std::sin(50.26548f*u+85*v);
                const float twill=std::sin(75.4f*u-120*v);
                const auto fleck=glm::smoothstep(.57f,.89f,std::sin(12.56637f*u+20*v));
                c=f.lace*(1.11f+.12f*pick+.1f*twill+.17f*noise-.68f*fleck);
                c+=f.lace*.32f*glm::smoothstep(.91f,1.f,pick);
                bump+=V2(.16f*pick,.15f*twill);
                rough=.79f;
                break;
            }
            case TrimSurface::brass:
                ao=.43f+.57f*glm::smoothstep(.03f,.38f,1-v);
                c=f.metal*(.97f+.14f*noise)*(pbr?1.f:ao*(.86f+.31f*std::sin(11*u+v*7)));
                metal=.84f;rough=.32f;
                break;
            case TrimSurface::facing: {
                const float d=std::abs(u-.5f);
                const float st=1-glm::smoothstep(.014f,.036f,std::abs(d-.273f));
                const float stitch=glm::smoothstep(.12f,.23f,glm::fract(v*41));
                c=glm::mix(leather*(1.14f-.5f*glm::smoothstep(.26f,.48f,d)),thread,st*stitch*.91f);
                rough=.45f;
                break;
            }
            case TrimSurface::tongue: {
                const float stitch=1-glm::smoothstep(.001f,.0035f,std::abs(v-.055f));
                c*=.69f+.12f*std::cos(7*(u-.5f))+.10f*noise;
                c=glm::mix(c,thread*.72f,stitch*glm::smoothstep(.15f,.33f,glm::fract(u*12)));
                rough=.66f;
                break;
            }
            case TrimSurface::cuff: {
                const float crease=std::abs(v-.60f);
                c=leather*V3(.31f,.42f,.61f)*(.95f+.20f*noise+.1f*dye(V2(u,v)*8.f));
                c*=.62f+.38f*glm::smoothstep(0.f,.036f,crease);
                const float st=1-glm::smoothstep(.006f,.024f,std::abs(v-.81f));
                c=glm::mix(c,thread*.74f,st*glm::smoothstep(.15f,.28f,glm::fract(u*18)));
                rough=.52f;
                break;
            }
            case TrimSurface::welt: {
                c=leather*V3(.84f,.88f,.92f)*(.82f+.25f*noise);
                c*=1-.36f*glm::smoothstep(.57f,.65f,v);
                const float st=1-glm::smoothstep(.035f,.105f,std::abs(v-.44f));
                c=glm::mix(c,thread*1.12f,st*glm::smoothstep(.09f,.23f,glm::fract(u*28)));
                rough=.64f;
                break;
            }
            case TrimSurface::rubber:
                ao=.62f+.38f*glm::smoothstep(0.f,.45f,v);
                c=f.rubber*(pbr?1.f:ao);
                rough=.78f;
                break;
            default: break;
            }
            const auto normal=glm::normalize(V3(bump,1));
            const Id k=(y*size+x)*4;
            for (int j=0;j<3;++j) {
                out.base_color_rgba[k+j]=byte(c[j]*(1+.085f*noise));
                if (pbr) out.normal_rgba[k+j]=byte(.5f+.5f*normal[j]);
            }
            if (pbr) {
                out.metallic_roughness_rgba[k]=byte(ao);
                out.metallic_roughness_rgba[k+1]=byte(rough+.09f*noise);
                out.metallic_roughness_rgba[k+2]=byte(metal);
            }
        }
    }
    return out;
}
} // namespace

BakedPbrTextureSet textures(const Garment& g,Id resolution) {
    auto out=make_atlas(g.pattern,resolution,true);
    ClothShell shell;
    const auto& s=g.sheet;
    shell.build(g.pattern,s);
    std::vector<V2> ao(s.points.size());
    shell.occlusion(s,ao);
    std::array<PanelTile,max_panels> tiles{};
    for (Id i=0;i<g.pattern.panels.size();++i) tiles[i]=atlas_tile(g.pattern,i);
    const auto uv=[&](Id i) {
        const auto& v=s.points[i];
        const auto p=tiles[v.panel].uv(v.local);
        return V2(p.x,1-p.y)*float(out.width)-.5f;
    };
    const auto cross=[](V2 a,V2 b){return a.x*b.y-a.y*b.x;};
    // Bake the same fold horizon into the occlusion channel. The fabric
    // colour, print and metallic trims remain independent of lighting.
    for (auto [a,b,c]:s.faces) {
        const auto p=uv(a),q=uv(b),r=uv(c);
        const auto e=q-p,f=r-p;
        const auto det=cross(e,f);
        if (std::abs(det)<1.e-8f) continue;
        const glm::ivec2 lo(glm::max(glm::min(p,glm::min(q,r)),V2(0)));
        const glm::ivec2 hi(glm::min(glm::max(p,glm::max(q,r)),V2(float(out.width-1))));
        for (int y=lo.y;y<=hi.y;++y) for (int x=lo.x;x<=hi.x;++x) {
            const auto d=V2(float(x),float(y))-p;
            const float u=cross(d,f)/det,v=cross(e,d)/det;
            if (u<0 || v<0 || u+v>1.f) continue;
            const float shade=ao[a].x*(1-u-v)+ao[b].x*u+ao[c].x*v;
            auto& pixel=out.metallic_roughness_rgba[(Id(y)*out.width+Id(x))*4];
            pixel=std::min(pixel,byte(shade));
        }
    }
    return out;
}

std::vector<std::uint8_t> preview_atlas(const Pattern& p,const Sheet& s,Id resolution,std::vector<V2>& uv,
                                        std::span<V2> lining_uv) {
    auto map=make_atlas(p,resolution,false);
    std::array<PanelTile,max_panels> atlas{},inner{};
    for (Id i=0;i<p.panels.size();++i) {
        atlas[i]=atlas_tile(p,i);
        inner[i]=atlas_tile(p,i,true);
    }
    uv.clear();
    uv.reserve(s.points.size());
    for (const auto& point:s.points) {
        const auto tex=atlas[point.panel].uv(point.local);
        if (uv.size()<lining_uv.size()) {
            const auto q=inner[point.panel].uv(point.local);
            lining_uv[uv.size()]={q.x,1-q.y};
        }
        uv.emplace_back(tex.x,1-tex.y);
    }
    // The GUI samples UNORM into a linear target. Use a white texel in
    // the unused gutter for adjacent mannequin triangles in the same draw.
    for (Id i=0;i<map.base_color_rgba.size();i+=4)
        for (Id k=0;k<3;++k) {
            auto& c=map.base_color_rgba[i+k];
            c=std::uint8_t((Id(c)*c+127)/255);
        }
    std::fill_n(map.base_color_rgba.begin(),4,std::uint8_t{255});
    return std::move(map.base_color_rgba);
}
} // namespace nane::tailoring
