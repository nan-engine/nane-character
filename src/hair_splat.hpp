#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace nane::hair {
// A local projection of an axial Gaussian. x and y are points projected
// through the surface chart in texels. z retains their distance above it.
// Covariance in the tangent plane is sigma^2 I + (0.48 delta)^2, plus a
// pixel reconstruction filter. Weight is proportional to the area of the
// original projected shaft, so sub-texel hairs do not grow with the filter.
template<class Deposit>
inline void splat(glm::vec3 a,glm::vec3 b,float width,float density,int w,int h,Deposit&& deposit) {
    constexpr float cutoff=7.84F;
    const auto center=.5F*(a+b);
    const glm::vec2 delta=b-a;
    const float length2=glm::dot(delta,delta);
    const float len=std::sqrt(std::max(length2,.00001F));
    const glm::vec2 dir=length2>.00001F?delta/len:glm::vec2(1,0);
    const float r2=.119F+.086F*width*width;
    const float t2=r2+.23F*length2;
    const float area=std::max(len,width)*width;
    const float strength=density*area/(6.2831853F*std::sqrt(r2*t2));
    const float A=dir.x*dir.x/t2+dir.y*dir.y/r2;
    const float B=dir.x*dir.y*(1/t2-1/r2);
    const float C=dir.y*dir.y/t2+dir.x*dir.x/r2;
    const float overhang=std::sqrt(cutoff*r2);
    const auto span=glm::abs(delta)*1.35F+overhang;
    const int left=std::max(0,int(std::ceil(center.x-span.x-.5F)));
    const int right=std::min(w-1,int(std::floor(center.x+span.x-.5F)));
    const int bottom=std::max(0,int(std::ceil(center.y-span.y-.5F)));
    const int top=std::min(h-1,int(std::floor(center.y+span.y-.5F)));
    const float slope=.23F*(b.z-a.z)/t2;
    for (int y=bottom;y<=top;++y) {
        const float dy=float(y)+.5F-center.y;
        for (int x=left;x<=right;++x) {
            const float dx=float(x)+.5F-center.x;
            const float distance2=(A*dx+2*B*dy)*dx+C*dy*dy;
            if (distance2>=cutoff) continue;
            const float z=center.z+slope*(dx*delta.x+dy*delta.y);
            const auto amount=strength*std::exp(-.5F*distance2);
            deposit(y*w+x,amount,z);
        }
    }
}
} // namespace nane::hair
