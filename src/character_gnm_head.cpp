#include "character_gnm_head.hpp"

#include "cooked_texture_asset.hpp"
#include "png_encoder.hpp"
#include <fstream>

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace nane {
namespace {

// Coordinates in the neutral GNM v4 portrait, in metres, relative to the eyes.
// Overlapping falloffs move lips, teeth and the eyelid surfaces together.
glm::vec3 shape_face(glm::vec3 p, const CharacterFaceParams& f) {
    const auto falloff = [](float v, float center, float radius) {
        return 1.F - glm::smoothstep(.25F, 1.F, std::abs(v - center) / radius);
    };
    const float x = std::abs(p.x);
    const float side = p.x < 0.F ? -1.F : 1.F;
    const auto region = [&](float cx, float cy, float rx, float ry) {
        return falloff(x, cx, rx) * falloff(p.y, cy, ry);
    };
    const auto front = glm::smoothstep(-.065F, -.018F, p.z);
    const auto eye = region(.031F, 0.F, .032F, .026F);
    const auto mouth = region(0.F, -.071F, .056F, .028F);
    const auto nose = region(0.F, -.031F, .030F, .037F);
    const float jaw = region(.05F, -.080F, .060F, .056F);
    const float cheek = region(.052F, -.027F, .040F, .040F);
    const auto chin = region(0.F, -.106F, .060F, .038F);
    const auto brow = region(.030F, .020F, .050F, .023F);
    glm::vec3 delta{};
    delta.x = p.x * (.34F * (f.jaw_width - .5F) * jaw +
                     .56F * (f.nose_width - .45F) * nose +
                     .48F * (f.mouth_width - .5F) * mouth);
    delta.y = -.024F * (f.chin_length - .5F) * chin - .014F * (f.nose_length - .5F) * nose +
              (p.y + .071F) * .55F * (f.lip_fullness - .5F) * mouth;
    delta.z = .024F * (f.nose_length - .5F) * nose +
              .016F * (f.cheekbone_prominence - .5F) * cheek +
              .016F * (f.brow_ridge - .45F) * brow +
              .008F * (f.lip_fullness - .5F) * mouth;
    delta.x += side * (.017F * (f.eye_spacing - .5F) * eye +
                       .012F * (f.cheekbone_prominence - .5F) * cheek);
    delta += (p - glm::vec3(side * .031F, 0.F, 0.F)) * (.38F * (f.eye_size - .55F) * eye);
    return p + front * delta;
}

struct Placement {
    glm::vec3 eyes;
    glm::vec3 neck;
    float scale;
    float stature;
    const CharacterFaceParams& face;

    glm::vec3 position(glm::vec3 p) const {
        const glm::vec3 local = p - glm::vec3(0.F, 1.6135F, .070F);
        const auto shaped = eyes + scale * shape_face(local, face);
        if (p.y >= 1.51F) return shaped;
        // Fit the neutral throat to the neck joint before trimming. Reserve
        // the undersurface of the jaw so it keeps the expression deltas.
        const auto lower = neck + stature * glm::vec3(p.x * 1.12F, p.y - 1.466F, p.z + .037F);
        const float end = glm::mix(1.511F, 1.492F, glm::smoothstep(.004F, .045F, p.z));
        return glm::mix(lower, shaped, glm::smoothstep(1.472F, end, p.y));
    }
};


// Both skins keep their own UVs and tangent frames. Clip at the neck joint,
// split both cut edges at the union of their samples and give each pair the
// exact same position, normal and weights. No reordering of NMR1 vertices.
struct NeckJoin {
    glm::vec3 center;
    float stature;

    static constexpr int turns = 1 << 19;
    static constexpr float radians = 6.28318530718F / float(turns);
    static constexpr float width = .060F, depth = .055F;
    static int key(glm::vec3 p) {
        return (int(std::lround(std::atan2(p.x / width, p.z / depth) / radians)) + turns) % turns;
    }
    static int arc(int a, int b) {
        return ((b - a + turns + turns / 2) % turns) - turns / 2;
    }
    static glm::vec3 position(const CookedModelVertex& v) {
        return {v.position[0], v.position[1], v.position[2]};
    }
    glm::vec3 point(int k) const {
        return center + stature * glm::vec3(width * std::sin(k * radians), 0.F, depth * std::cos(k * radians));
    }
    glm::vec3 normal(int k) const {
        return glm::normalize(glm::vec3(std::sin(k * radians), .15F, width / depth * std::cos(k * radians)));
    }

    void shape(CookedModelVertex& v, bool upper) const {
        const auto p = position(v);
        const auto d = (p - center) / stature;
        const float dist = upper ? d.y : -d.y;
        const float fade = upper ? .026F : .033F;
        if (dist > fade || std::abs(d.x) > .11F || std::abs(d.z) > .12F) return;
        const int k = key(d);
        const float weight = 1.F - glm::smoothstep(0.F, fade, dist);
        const glm::vec3 radial = point(k) - center;
        glm::vec3 target = center + radial * (1.F - .15F * d.y);
        target.y = p.y;
        const auto shaped = glm::mix(p, target, weight);
        const glm::vec3 old(v.normal[0], v.normal[1], v.normal[2]);
        const auto mixed = glm::mix(old, normal(k), weight);
        const auto n = glm::dot(mixed, mixed) > .0001F ? glm::normalize(mixed) : normal(k);
        v.position = {shaped.x, p.y, shaped.z};
        v.normal = {n.x, n.y, n.z};
    }

    struct Cut {
        int angle{};
        glm::vec2 uv{};
    };
    struct Boundary {
        std::uint32_t anchor{};
        Cut from{}, to{};
    };

    Cut intersect(const CookedModelVertex& v0, const CookedModelVertex& v1) const {
        const auto p = position(v0), q = position(v1);
        const float t = (center.y - p.y) / (q.y - p.y);
        const glm::vec2 uv0(v0.texcoord[0], v0.texcoord[1]), uv1(v1.texcoord[0], v1.texcoord[1]);
        return {key(glm::mix(p, q, t) - center), glm::mix(uv0, uv1, t)};
    }

    std::uint32_t append(CharacterMeshBuildResult& m, int k, glm::vec2 uv,
                         const CookedModelVertex& ref) const {
        const auto p = point(k);
        const auto n = normal(k);
        const glm::vec3 t(ref.tangent[0], ref.tangent[1], ref.tangent[2]);
        const auto tangent = glm::normalize(glm::abs(glm::dot(t,n)) < .98F && glm::dot(t,t) > .01F ?
            t - n * glm::dot(t,n) : glm::vec3(n.z, 0.F, -n.x));
        const auto index = static_cast<std::uint32_t>(m.vertices.size());
        m.vertices.push_back({{p.x,p.y,p.z}, {n.x,n.y,n.z}, {uv.x,uv.y},
                              {tangent.x, tangent.y, tangent.z, ref.tangent[3]}});
        m.skin_vertices.push_back({{5,0,0,0}, {1.F,0.F,0.F,0.F}});
        m.vertex_paint_targets.push_back(static_cast<std::uint8_t>(CharacterPaintTarget::skin));
        return index;
    }

    bool sew(CharacterMeshBuildResult& m, std::string& error) const {
        std::vector<std::uint32_t> indices;
        indices.reserve(m.indices.size());
        std::array<std::vector<Boundary>, 2> sides;
        std::set<int> samples;
        // Intersect from the kept endpoint to make shared edges bit-identical.
        for (const auto& part : m.submeshes) {
            const bool upper = part.name == "gnm_skin";
            if (!upper && part.name != "skin") continue;
            auto& segments = sides[upper];
            const auto tris = std::span(m.indices).subspan(part.first_index, part.index_count);
            for (std::size_t i = 0; i < tris.size(); i += 3) {
                const auto kept = [&](unsigned j) {
                    const auto y = m.vertices[tris[i + j % 3]].position[1];
                    return upper ? y > center.y : y < center.y;
                };
                for (unsigned j = 0; j < 3; ++j) {
                    if (!kept(j) || kept(j + 2)) continue;
                    const auto a = tris[i+j], b = tris[i+(j+1)%3], c = tris[i+(j+2)%3];
                    const auto enter = intersect(m.vertices[a], m.vertices[c]);
                    const auto exit = kept(j+1) ? intersect(m.vertices[b], m.vertices[c])
                                                : intersect(m.vertices[a], m.vertices[b]);
                    samples.insert(enter.angle);
                    samples.insert(exit.angle);
                    segments.push_back({a, exit, enter});
                    break;
                }
            }
        }
        if (samples.size() < 3 || samples.size() > 8192 || sides[0].empty() || sides[1].empty()) {
            error = "Could not find both neck contours.";
            return false;
        }
        // Each side must be a closed contour winding once around the neck.
        for (const auto& side : sides) {
            std::int64_t winding = 0;
            for (const auto& segment : side) winding += arc(segment.from.angle, segment.to.angle);
            if (std::abs(winding) != turns) { error = "Incomplete neck contour."; return false; }
        }
        std::vector<bool> shaped(m.vertices.size());
        for (auto& part : m.submeshes) {
            const auto tris = std::span(m.indices).subspan(part.first_index, part.index_count);
            part.first_index = static_cast<std::uint32_t>(indices.size());
            const bool upper = part.name == "gnm_skin";
            if (!upper && part.name != "skin") {
                indices.insert(indices.end(), tris.begin(), tris.end());
                continue;
            }
            auto boundary = sides[upper].begin();
            for (std::size_t i = 0; i < tris.size(); i += 3) {
                unsigned inside = 0, start = 0;
                for (unsigned j = 0; j < 3; ++j) {
                    const auto id = tris[i+j];
                    const auto y = m.vertices[id].position[1];
                    if (upper ? y > center.y : y < center.y) {
                        inside |= 1U << j;
                        if (!shaped[id]) { shape(m.vertices[id], upper); shaped[id] = true; }
                    }
                }
                if (!inside) continue;
                if (inside == 7U) { indices.insert(indices.end(), tris.begin()+i, tris.begin()+i+3); continue; }
                while (!(inside & (1U << start)) || (inside & (1U << ((start+2)%3)))) ++start;
                const auto& segment = *boundary++;
                const auto a = segment.anchor;
                const auto& f = segment.from;
                const auto& t = segment.to;
                const auto delta = arc(f.angle, t.angle);
                auto last = append(m, f.angle, f.uv, m.vertices[a]);
                if (inside & (1U << ((start+1)%3)))
                    indices.insert(indices.end(), {a, tris[i+(start+1)%3], last});
                if (!delta) continue;
                auto it = samples.find(f.angle);
                while (*it != t.angle) {
                    if (delta > 0) { if (++it == samples.end()) it = samples.begin(); }
                    else { if (it == samples.begin()) it = samples.end(); --it; }
                    const float u = float(arc(f.angle,*it)) / float(delta);
                    const auto next = append(m, *it, glm::mix(f.uv,t.uv,u), m.vertices[a]);
                    indices.insert(indices.end(), {a, last, next});
                    last = next;
                }
            }
            part.index_count = static_cast<std::uint32_t>(indices.size() - part.first_index);
        }
        m.indices = std::move(indices);
        return true;
    }
};

bool head_part(std::string_view name, bool hair) {
    return name == "brow" || name == "enamel" || name == "eye" || name == "gum" ||
           name == "mouth" || name == "shade" || name == "skin" ||
           (hair && (name == "hair" || name == "basehair"));
}

template<class Mesh, class Part, class Fn>
void skin_texels(const Mesh& source, const Part& part, glm::vec2 size, float low, float high, Fn&& fn) {
    const auto texel = [&](const CookedModelVertex& v) {
        return glm::vec2(v.texcoord[0], 1.F - v.texcoord[1]) * size - .5F;
    };
    const auto cross = [](glm::vec2 a, glm::vec2 b) { return a.x*b.y - a.y*b.x; };
    const auto triangles = std::span(source.indices).subspan(part.first_index, part.index_count);
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const auto& a = source.vertices[triangles[i]];
        const auto& b = source.vertices[triangles[i+1]];
        const auto& c = source.vertices[triangles[i+2]];
        const auto pa = NeckJoin::position(a), pb = NeckJoin::position(b), pc = NeckJoin::position(c);
        if (std::min({pa.y,pb.y,pc.y}) >= high || std::max({pa.y,pb.y,pc.y}) <= low) continue;
        const auto ua = texel(a), ub = texel(b), uc = texel(c);
        const auto lo = glm::clamp(glm::min(ua,glm::min(ub,uc)),glm::vec2(0.F),size-1.F);
        const auto hi = glm::clamp(glm::max(ua,glm::max(ub,uc)),glm::vec2(0.F),size-1.F);
        const float area = cross(ub-ua,uc-ua);
        if (!std::isfinite(area) || std::abs(area) < 1.e-7F) continue;
        for (int y = int(std::ceil(lo.y)); y <= int(hi.y); ++y) {
            for (int x = int(std::ceil(lo.x)); x <= int(hi.x); ++x) {
                const auto d = glm::vec2(x,y)-ua;
                const float v = cross(d,uc-ua)/area, w = cross(ub-ua,d)/area;
                if (!std::isfinite(v) || !std::isfinite(w) || v < -.00001F || w < -.00001F || v+w > 1.00001F) continue;
                const auto p = pa + v*(pb-pa) + w*(pc-pa);
                fn(p, x, y);
            }
        }
    }
}

// Fade the body's coarser pore normals and its specular response over the last
// two centimetres. Do this before clipping, so filtering across the cut samples
// valid texels on both sides.
void match_neck_material(const CharacterMeshBuildResult& mesh, BakedPbrTextureSet& skin,
                         float height, float stature) {
    const auto part = std::ranges::find(mesh.submeshes, "skin", &CharacterSubmeshBuild::name);
    if (part == mesh.submeshes.end() || !skin.width || !skin.height) return;
    const auto bytes = std::size_t(skin.width)*skin.height*4;
    if (skin.normal_rgba.size() != bytes || skin.metallic_roughness_rgba.size() != bytes) return;
    skin_texels(mesh, *part, glm::vec2(skin.width,skin.height), height-.025F*stature, height+.03F*stature,
        [&](glm::vec3 p, int x, int y) {
            const auto i = (std::size_t(y)*skin.width + x)*4;
            const float amount = glm::smoothstep(-.024F,-.004F,(p.y-height)/stature);
            const auto blend = [&](std::uint8_t& value, float target) {
                value = static_cast<std::uint8_t>(glm::mix(float(value),target,amount)+.5F);
            };
            blend(skin.normal_rgba[i],128.F);
            blend(skin.normal_rgba[i+1],128.F);
            blend(skin.normal_rgba[i+2],255.F);
            blend(skin.metallic_roughness_rgba[i],255.F);
            blend(skin.metallic_roughness_rgba[i+1],178.F);
        });
}

// Re-bake the transition in the portrait's own UV layout, before the neck is
// cut. Texels below the cut provide padding for the mip levels. The source
// atlas and the NMR1 animation data are never written to.
bool bake_neck_skin(const CharacterPackage& pkg, const CookedModelAsset& source,
                    const CookedModelSubmesh& part, const CookedModelMaterial& mat,
                    CookedTextureAsset& image, bool normal_map, const std::filesystem::path& output,
                    std::string& error) {
    if (image.pixel_format != CookedTexturePixelFormat::rgba8_unorm ||
        output.extension() != ".png" || !image.width || !image.height ||
        image.row_stride_bytes != 4ULL * image.width ||
        image.pixels.size() != std::size_t(image.row_stride_bytes) * image.height) return true;

    // Match the generated body baker in linear space, including the portrait's
    // PBR multiplier. The source sRGB is already shaded under the mandible.
    glm::vec3 base;
    for (int i = 0; i < 3; ++i) {
        const float s = pkg.body.skin_color[i];
        const float linear = s <= .04045F ? s / 12.92F : std::pow((s + .055F) / 1.055F, 2.4F);
        const float c = .96F * linear / std::max(.01F, mat.factors.base_color[i]);
        base[i] = 255.F * (c <= .0031308F ? c * 12.92F : 1.055F * std::pow(c, 1.F / 2.4F) - .055F);
    }
    const glm::vec2 size(float(image.width), float(image.height));
    // Use microcontrast from a clean patch of lateral stubble, without
    // projecting the donor cheek's lighting or features onto the chin.
    const auto detail = [&](const glm::vec3& p) {
        const auto sample = [&](float u, float v) {
            const auto x = std::min(image.width-1, std::uint32_t(glm::clamp(u,0.F,1.F) * size.x));
            const auto y = std::min(image.height-1, std::uint32_t(glm::clamp(v,0.F,1.F) * size.y));
            return float(image.pixels[std::size_t(y)*image.row_stride_bytes + 4*x + 1]);
        };
        const float u = .632F + .75F*p.x + .42F*(p.z - .065F);
        const float v = .544F - .35F*p.x + .81F*(p.z - .065F);
        const float mean = .25F * (sample(u-.004F,v)+sample(u+.004F,v)+
                                    sample(u,v-.004F)+sample(u,v+.004F));
        return glm::clamp(sample(u,v)-mean,-24.F,24.F);
    };
    skin_texels(source,part,size,1.40F,1.529F,[&](glm::vec3 p, int x, int y) {
        const auto index = std::size_t(y)*image.row_stride_bytes + std::size_t(x)*4;
        auto* rgb = image.pixels.data() + index;
        if (normal_map) {
            // Each side has a different tangent basis. Fade both to the shared geometric normal.
            const float strength = glm::smoothstep(1.469F, 1.483F, p.y);
            for (int j = 0; j < 3; ++j)
                rgb[j] = static_cast<std::uint8_t>(glm::mix(j == 2 ? 255.F : 128.F, float(rgb[j]), strength) + .5F);
            return;
        }
        const float rear = 1.F - glm::smoothstep(-.065F,.022F,p.z);
        const float transition = 1.F - glm::smoothstep(1.472F,1.498F + .031F*rear,p.y);
        const float chin = pkg.gnm_two_view ?
            (1.F - glm::smoothstep(.030F,.056F,std::abs(p.x))) *
            (1.F - glm::smoothstep(1.501F,1.513F,p.y)) *
            glm::smoothstep(.019F,.043F,p.z) : 0.F;
        if (transition == 0.F && chin == 0.F) return;
        glm::vec3 color(rgb[0],rgb[1],rgb[2]);
        if (chin > 0.F) {
            const float tip = glm::smoothstep(.055F,.109F,p.z);
            const auto tone = base * glm::vec3(.62F,.65F,.68F) * (.86F + .27F*tip);
            color = glm::mix(color, tone + detail(p)*.69F, chin);
        }
        color = glm::mix(color, base, transition);
        for (int j = 0; j < 3; ++j)
            rgb[j] = static_cast<std::uint8_t>(glm::clamp(color[j]+.5F,0.F,255.F));
    });
    const auto png = encode_png_rgba(image.pixels, image.width, image.height);
    if (!png) { error = "Failed to bake linked head texture: " + png.error; return false; }
    std::ofstream stream(output, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(png.bytes.data()), static_cast<std::streamsize>(png.bytes.size()));
    stream.close();
    if (!stream) { error = "Failed to write linked head texture."; return false; }
    return true;
}

// Reuse only dependencies validated by the asset loaders. Portrait materials
// use sibling files. Never copy the rest of the source project into a cook.
bool stage_material(const CharacterPackage& pkg, const CookedModelAsset& source, const CookedModelSubmesh& part,
                    const std::filesystem::path& root, const CookedModelMaterial& mat,
                    const std::filesystem::path& staging, std::set<std::filesystem::path>& copied,
                    std::string& error) {
    const auto stage = [&](const std::filesystem::path& file) {
        if (file.has_parent_path() || file.empty()) {
            error = "GNM head dependencies must be siblings of the model.";
            return false;
        }
        if (!copied.insert(file).second) return true;
        std::error_code ec;
        if (!std::filesystem::copy_file(root / file, staging / file, ec)) {
            error = "Could not stage head dependency " + file.string() + ": " + ec.message();
            return false;
        }
        return true;
    };
    if (!stage(mat.relative_path)) return false;
    for (const auto& tex : {mat.base_color_texture, mat.normal_texture, mat.metallic_roughness_texture}) {
        if (!tex || copied.contains(*tex)) continue;
        auto texture = load_cooked_texture_asset(root, *tex);
        if (!texture) { error = texture.error().message; return false; }
        if (!stage(*tex) || !stage(texture.value().source_relative_path)) return false;
        if (part.name == "skin" && (tex == mat.base_color_texture || tex == mat.normal_texture) &&
            !bake_neck_skin(pkg, source, part, mat, texture.value(), tex == mat.normal_texture,
                            staging / texture.value().source_relative_path, error))
            return false;
    }
    return true;
}

void scale_deltas(std::vector<std::uint8_t>& bytes, float scale) {
    if (std::abs(scale - 1.F) < .0001F) return;
    // Each NMR1 record contains 3 half position deltas and 3 half normal deltas.
    for (std::size_t i = 16; i + 12 <= bytes.size(); i += 12) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            std::uint16_t packed{};
            std::memcpy(&packed, bytes.data() + i + axis * 2, sizeof(packed));
            packed = glm::packHalf1x16(glm::unpackHalf1x16(packed) * scale);
            std::memcpy(bytes.data() + i + axis * 2, &packed, sizeof(packed));
        }
    }
}
} // namespace

bool bind_gnm_head(const CharacterPackage& pkg, CharacterMeshBuildResult& mesh,
                   const std::filesystem::path& staging_dir, CharacterHeadBinding& binding,
                   CharacterCookReport& report, std::string& error,
                   std::span<BakedPbrTextureSet> body_maps) {
    const auto root = pkg.gnm_head.parent_path();
    auto& bytes = binding.morphs;
    auto loaded = load_model_with_morphs(root, pkg.gnm_head.filename(), {}, bytes);
    if (!loaded) { error = "GNM head: " + loaded.error().message; return false; }
    auto& source = loaded.value();
    auto& rig = mesh.skeleton;
    auto& bones = rig.bones;
    auto& face = source.skeleton;
    if (bytes.size() < 16 || bones.size() < character_total_bone_count ||
        face.find_bone_index("Head") != 1 || face.find_bone_index("Chest") != 2 ||
        face.find_bone_index("morph:jaw_drop") < 0 || !source.is_skinned()) {
        error = "Expected an OpenXR GNM portrait with Head, Chest and NMR1 morphs.";
        return false;
    }
    std::uint32_t prefix{}, count{}, first{};
    std::memcpy(&prefix, bytes.data() + 4, 4);
    std::memcpy(&count, bytes.data() + 8, 4);
    std::memcpy(&first, bytes.data() + 12, 4);
    if (first != 3 || first + count != face.bones.size() || count > max_skeleton_bones - bones.size() ||
        prefix > source.vertices.size() || source.vertices.size() > UINT32_MAX - mesh.vertices.size() ||
        source.indices.size() > UINT32_MAX - mesh.indices.size()) {
        error = "Incompatible GNM morph or geometry count.";
        return false;
    }
    binding.vertex_prefix = prefix;
    const auto first_slot = static_cast<std::uint32_t>(bones.size());
    std::memcpy(bytes.data() + 12, &first_slot, 4);
    bones.insert(bones.end(), face.bones.begin() + first, face.bones.end());
    const auto joint = [&](std::size_t i) { return glm::vec3(glm::inverse(bones[i].inverse_bind_matrix)[3]); };
    const float stature = pkg.body.height_meters / 1.78F;
    const Placement fit{.5F * (joint(43) + joint(44)), joint(5),
        stature * pkg.body.face.head_scale, stature, pkg.body.face};
    scale_deltas(bytes, fit.scale);


    const bool hair = pkg.wardrobe.hair_style == HairStyle::short_crop;
    const bool collar = pkg.gnm_knit_collar && (pkg.wardrobe.top_style == TopGarmentStyle::trench_coat ||
        pkg.wardrobe.top_style == TopGarmentStyle::jacket || pkg.wardrobe.top_style == TopGarmentStyle::hoodie);
    std::vector<std::uint32_t> map(source.vertices.size(), UINT32_MAX);
    std::uint32_t n = prefix;
    for (std::uint32_t i = 0; i < prefix; ++i) map[i] = i;
    std::set<std::filesystem::path> copied;
    const auto body_indices = mesh.indices.size();
    std::uint32_t shirt_begin = 0, shirt_end = 0;
    bool has_skin = false;
    for (const auto& part : source.submeshes) {
        const bool shirt = collar && part.name == "shirt";
        if (!head_part(part.name, hair) && !shirt) continue;
        has_skin |= part.name == "skin";
        if (part.material_index >= source.materials.size()) { error = "Invalid GNM material."; return false; }
        const auto& mat = source.materials[part.material_index];
        if (!staging_dir.empty() && !stage_material(pkg, source, part, root, mat, staging_dir, copied, error))
            return false;
        binding.materials.push_back(mat.relative_path.generic_string());
        CharacterSubmeshBuild dst;
        dst.name = "gnm_" + part.name;
        dst.paint_target = (part.name == "hair" || part.name == "basehair" || part.name == "brow")
            ? CharacterPaintTarget::hair : CharacterPaintTarget::skin;
        if (shirt) dst.paint_target = CharacterPaintTarget::outfit_primary;
        dst.material = mat.factors;
        dst.material_index = static_cast<std::uint32_t>(mesh.submeshes.size());
        dst.first_index = static_cast<std::uint32_t>(mesh.indices.size());
        dst.index_count = static_cast<std::uint32_t>(part.index_count);
        if (shirt) shirt_begin = n;
        for (const auto index : std::span(source.indices).subspan(part.first_index, part.index_count)) {
            auto& remapped = map[index];
            if (remapped == UINT32_MAX) remapped = n++;
            mesh.indices.push_back(remapped);
        }
        if (shirt) shirt_end = n;
        mesh.submeshes.push_back(std::move(dst));
    }
    if (!has_skin) { error = "The linked GNM head is missing its skin surface."; return false; }
    report.cooked_file_count += static_cast<std::uint32_t>(copied.size());
    for (std::size_t i = 0; i < body_indices; ++i) mesh.indices[i] += n;
    mesh.vertices.insert(mesh.vertices.begin(), n, CookedModelVertex{});
    mesh.skin_vertices.insert(mesh.skin_vertices.begin(), n, CookedSkinVertex{});
    mesh.vertex_paint_targets.insert(mesh.vertex_paint_targets.begin(), n,
                                     static_cast<std::uint8_t>(CharacterPaintTarget::skin));
    for (std::size_t i = 0; i < map.size(); ++i) {
        const auto target = map[i];
        if (target == UINT32_MAX) continue;
        auto& vertex = mesh.vertices[target];
        vertex = source.vertices[i];
        const glm::vec3 p(vertex.position[0], vertex.position[1], vertex.position[2]);
        const bool shirt = target >= shirt_begin && target < shirt_end;
        auto pos = fit.position(p);
        if (shirt) {
            const float flare = glm::smoothstep(1.33F, 1.427F, p.y);
            pos = fit.neck + stature * glm::vec3(
                p.x * glm::mix(.54F, 1.16F, flare), p.y - 1.457F,
                (p.z + .004F) * glm::mix(.42F, 1.14F, flare) + .021F * flare);
        }
        for (int axis = 0; axis < 3; ++axis) vertex.position[axis] = pos[axis];
        mesh.bounds_min = glm::min(mesh.bounds_min, pos);
        mesh.bounds_max = glm::max(mesh.bounds_max, pos);
        auto& skin = mesh.skin_vertices[target];
        const float head = glm::smoothstep(1.474F, 1.538F, p.y);
        skin.joints = {6, 5, 0, 0};
        skin.weights = {head, 1.F - head, 0.F, 0.F};
        if (i >= prefix) mesh.vertex_paint_targets[target] = static_cast<std::uint8_t>(CharacterPaintTarget::hair);
        if (shirt) {
            const float neck = glm::smoothstep(1.37F, 1.45F, p.y);
            skin.joints = {5, 4, 0, 0};
            skin.weights = {neck, 1.F - neck, 0.F, 0.F};
            mesh.vertex_paint_targets[target] = static_cast<std::uint8_t>(CharacterPaintTarget::outfit_primary);
        }
    }

    const NeckJoin neck{fit.neck + glm::vec3(0.F, 0.F, .018F * stature), stature};
    const auto skin = std::ranges::find(body_maps, "skin", &BakedPbrTextureSet::slot_name);
    if (skin != body_maps.end()) match_neck_material(mesh, *skin, neck.center.y, stature);
    if (!neck.sew(mesh, error)) return false;

    // The portrait rotates around world-space pivots. Use the full skeleton's
    // local neck/chest pivots; copying the old translations would detach it.
    for (auto& clip : source.animations) {
        for (auto& track : clip.tracks) {
            if (track.bone_name == "Chest") track.bone_name = bones[4].name;
            if (!track.bone_name.starts_with("morph:")) track.translations.clear();
            track.bone_index = rig.find_bone_index(track.bone_name);
            if (track.bone_index < 0) { error = "Unsupported portrait animation track."; return false; }
        }
        clip.looping = true;
        binding.clips.push_back(std::move(clip));
    }
    return true;
}

void apply_gnm_expression(const CookedSkeletonAsset& skeleton,
                          const FacialPreviewParams& f, SkeletonPose& pose) noexcept {
    const auto set = [&](std::string_view name, float value) {
        if (value == 0.F) return;
        const auto index = skeleton.find_bone_index(name);
        if (index >= 0 && static_cast<std::size_t>(index) < pose.bone_count) {
            auto& x = pose.local[static_cast<std::size_t>(index)].translation.x;
            x = std::clamp(x + value, -1.F, 1.F);
        }
    };
    set("morph:jaw_drop", .65F * f.jaw_open);
    set("morph:eyes_closed_l", f.eye_blink);
    set("morph:eyes_closed_r", f.eye_blink);
    set("morph:lip_corner_puller_l", .75F * f.smile);
    set("morph:lip_corner_puller_r", .75F * f.smile);
    set("morph:lip_corner_depressor_l", .55F * f.frown);
    set("morph:lip_corner_depressor_r", .55F * f.frown);
    set("morph:outer_brow_raiser_l", .75F * f.brow_raise);
    set("morph:outer_brow_raiser_r", .75F * f.brow_raise);
    set("morph:inner_brow_raiser_l", .55F * f.brow_raise);
    set("morph:inner_brow_raiser_r", .55F * f.brow_raise);
    set("morph:lip_pucker_l", .50F * f.lip_round);
    set("morph:lip_pucker_r", .50F * f.lip_round);
    set("morph:lip_stretcher_l", .38F * f.lip_wide);
    set("morph:lip_stretcher_r", .38F * f.lip_wide);
    set("morph:upper_lip_raiser_l", .42F * f.upper_lip_raise);
    set("morph:upper_lip_raiser_r", .42F * f.upper_lip_raise);
    set("morph:lookX", f.eye_look.x);
    set("morph:lookY", f.eye_look.y);
    recompute_skeleton_pose_matrices(skeleton, pose);
}

bool read_face_take(const std::filesystem::path& file, AnimationClip& output, std::string& error) {
    AnimationClip clip;
    if (!load_cooked_anim_file(file, clip, error, 32ULL << 20)) return false;
    if (clip.duration_seconds <= 0 || clip.duration_seconds > 600 || clip.tracks.empty() ||
        clip.tracks.size() > 71 || !clip.events.empty()) {
        error = "Invalid face take duration or track count.";
        return false;
    }
    const auto& times = clip.tracks.front().translations;
    std::set<std::string_view> names;
    for (auto& track : clip.tracks) {
        track.bone_index = -1;
        if (!names.insert(track.bone_name).second || !track.scales.empty() ||
            !track.bone_name.starts_with("morph:")) {
            error = "Incompatible facial track: " + track.bone_name;
            return false;
        }
        if (!track.rotations.empty() || times.size() < 2 || times.size() > 18002 ||
            track.translations.size() != times.size() || times.front().time != 0.F ||
            times.back().time != clip.duration_seconds) {
            error = "Expected synchronized facial weight keys.";
            return false;
        }
        for (std::size_t i = 0; i < times.size(); ++i) {
            const auto& k = track.translations[i];
            if (k.time != times[i].time || (i && k.time <= times[i-1].time) ||
                !(std::abs(k.value.x) <= 1.F) || k.value.y || k.value.z) {
                error = "Invalid facial weight or timestamp.";
                return false;
            }
        }
    }
    if (!names.contains("morph:jaw_drop")) {
        error = "Missing OpenXR jaw channel.";
        return false;
    }
    output = std::move(clip);
    return true;
}

bool bind_face_take(const CookedSkeletonAsset& skeleton, AnimationClip& clip, std::string& error) {
    if (clip.tracks.empty() || std::ranges::any_of(clip.tracks, [&](const auto& track) {
            return !track.bone_name.starts_with("morph:") || track.translations.size() < 2 ||
                   track.translations.size() != clip.tracks.front().translations.size();
        })) {
        error = "Expected synchronized facial weight keys.";
        return false;
    }
    if (skeleton.find_bone_index("morph:jaw_drop") >= 0) {
        for (auto& track : clip.tracks) {
            track.bone_index = skeleton.find_bone_index(track.bone_name);
            if (track.bone_index < 0) {
                error = "Missing OpenXR channel " + track.bone_name;
                return false;
            }
        }
        return true;
    }
    // Keep the original OpenXR take on disk. A Studio package can switch
    // between its native mini-rig and a fitted GNM head without re-tracking.
    const bool portrait = skeleton.bones.size() >= character_high_bone_count &&
                          skeleton.bones[50].name == "Eyelid_Lower_L";
    const auto end = portrait ? character_high_bone_count : character_total_bone_count;
    if (skeleton.bones.size() < end || skeleton.bones[38].name != "Jaw" ||
        skeleton.bones[49].name != "Brow_Center") {
        error = "Choose a Studio character or a GNM OpenXR head.";
        return false;
    }
    const auto& times = clip.tracks.front().translations;
    std::vector<BoneAnimationTrack> tracks;
    for (auto i = character_body_bone_count; i < end; ++i) {
        auto& track = tracks.emplace_back();
        track.bone_index = static_cast<int>(i);
        track.bone_name = skeleton.bones[i].name;
        track.translations.reserve(times.size());
        track.rotations.reserve(times.size());
    }
    SkeletonPose pose;
    for (std::size_t i = 0; i < times.size(); ++i) {
        FacialPreviewParams f{};
        for (const auto& track : clip.tracks) {
            const auto key = std::string_view(track.bone_name).substr(6);
            const float value = track.translations[i].value.x;
            if (key == "jaw_drop") f.jaw_open = value;
            else if (key.starts_with("lip_corner_puller_")) f.smile += .5F * value;
            else if (key.starts_with("lip_corner_depressor_")) f.frown += .5F * value;
            else if (key.starts_with("outer_brow_raiser_")) f.brow_raise += .5F * value;
            else if (key.starts_with("eyes_closed_")) f.eye_blink += .5F * value;
            else if (key.starts_with("lip_pucker_")) f.lip_round += .5F * value;
            else if (key.starts_with("lip_stretcher_")) f.lip_wide += .5F * value;
            else if (key.starts_with("upper_lip_raiser_")) f.upper_lip_raise += .5F * value;
            else if (key == "lookX") f.eye_look.x = value * 2.8F;
            else if (key == "lookY") f.eye_look.y = value * 4.F;
        }
        set_bind_pose(skeleton, pose);
        apply_facial_preview_pose(skeleton, f, pose);
        for (auto& track : tracks) {
            const auto& local = pose.local[static_cast<std::size_t>(track.bone_index)];
            track.translations.push_back({times[i].time, local.translation});
            track.rotations.push_back({times[i].time, local.rotation});
        }
    }
    clip.tracks = std::move(tracks);
    return true;
}
} // namespace nane
