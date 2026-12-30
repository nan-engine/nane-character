#pragma once
#include "tailoring.hpp"

namespace nane::tailoring {
struct PanelTile {
    V2 lo, hi, origin, size;
    V2 uv(V2 p) const {return origin+size*(p-lo)/(hi-lo);}
    V2 local(V2 uv) const {return lo+(hi-lo)*(uv-origin)/size;}
};
[[nodiscard]] PanelTile atlas_tile(const Pattern&,Id piece,bool inside=false);
} // namespace nane::tailoring
