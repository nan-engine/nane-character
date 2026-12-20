#include "studio_grid.hpp"

#include "character_package.hpp"
#include "png_encoder.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <numbers>
#include <vector>

namespace nane::studio {
namespace {
using Json = nlohmann::json;
using Point = std::array<float, 3>;
constexpr float radius = 4.F;
constexpr float horizon = 94.F;
constexpr int texels_per_metre = 200;
constexpr int side = static_cast<int>(radius * 2.F) * texels_per_metre;
enum class Layer { grid, plain, background };

float smooth(float x) {
    x = std::clamp(x, 0.F, 1.F);
    return x * x * (3.F - 2.F * x);
}

float line(int index) {
    const int offset = std::abs(index * 2 + 1 - side);
    const auto distance = [offset](int period) {
        const int part = offset % period;
        return static_cast<float>(std::min(part, period - part)) * .5F;
    };
    // Filter both sides of the centre of each stroke before the mip chain is built.
    constexpr int metre = texels_per_metre * 2; // distances above use half-texel units
    return std::max({6.F * (1.F - smooth(distance(metre / 20) / .98F)),
                     13.F * (1.F - smooth(distance(metre / 10) / 1.05F)),
                     18.F * (1.F - smooth(distance(metre / 2) / 1.25F)),
                     26.F * (1.F - smooth(distance(metre) / 1.4F)),
                     35.F * (1.F - smooth(static_cast<float>(offset) / 3.8F))});
}

float floor_value(int x, int y, int resolution, bool grid) {
    const float scale = 2.F / static_cast<float>(resolution);
    const float dx = (static_cast<float>(x) + .5F) * scale - 1.F;
    const float dy = (static_cast<float>(y) + .5F) * scale - 1.F;
    const float r2 = dx * dx + dy * dy;
    const float fade = 1.F - smooth((r2 - .23F) / .76F);
    const float contact = 1.F / (1.F + 90.F * dx * dx + 190.F * dy * dy);
    const float value = 114.F + (grid ? std::max(line(x), line(y)) : 0.F) - 44.F * contact * contact;
    return horizon + (value - horizon) * fade;
}

bool write_layer(const std::filesystem::path& root, const std::string& name, int w, int h, Layer layer,
                 std::string& error) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4U, 255);
    for (int y = 0; y < h; ++y) {
        const auto v = 1.f - static_cast<float>(y) / static_cast<float>(h - 1);
        const auto shade = horizon - 42.F * smooth((v - .02F) / .34F);
        for (int x = 0; x < w; ++x) {
            const auto c = static_cast<std::uint8_t>(std::lround(
                layer == Layer::background ? shade : floor_value(x,y,w,layer == Layer::grid)));
            const auto i = (static_cast<std::size_t>(w) * y + x) * 4U;
            pixels[i] = c;
            pixels[i + 1] = c + 1;
            pixels[i + 2] = c + 3;
        }
    }
    const auto image = encode_png_rgba(pixels, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
    if (!image) {
        error = image.error;
        return false;
    }
    std::ofstream png(root / (name + ".png"), std::ios::binary);
    png.write(reinterpret_cast<const char*>(image.bytes.data()), static_cast<std::streamsize>(image.bytes.size()));
    png.close();
    const Json texture{
        {"schema","nane.asset"}, {"version",1}, {"kind","texture"}, {"name",name},
        {"source",name + ".png"}, {"source_format","png"}, {"origin","generated"},{"decode","deferred"},
        {"usage","base_color"}, {"color_space","srgb"}, {"width",w}, {"height",h}};
    const Json material{
        {"schema","nane.asset"}, {"version",1}, {"kind","material"}, {"name",name},
        {"pbr",{{"base_color",{1,1,1,1}},{"metallic",0},{"roughness",1},{"ambient_occlusion",1},{"model","unlit"}}},
        {"textures",{{"base_color",name + ".nanetexture.json"}}}};
    if (!png || !(std::ofstream(root / (name + ".nanetexture.json")) << texture) ||
        !(std::ofstream(root / (name + ".nanematerial.json")) << material)) {
        error = "Cannot write studio stage material.";
        return false;
    }
    return true;
}
} // namespace

bool write_stage(const std::filesystem::path& root, std::string& error) {
    if (!write_layer(root, "ruler", side, side, Layer::grid, error) ||
        !write_layer(root, "plain", 256, 256, Layer::plain, error) ||
        !write_layer(root, "horizon", 8, 256, Layer::background, error)) return false;

    std::vector<CookedModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    auto quad = [&](Point a, Point b, Point c, Point d, float bottom, float top, Point normal) {
        const auto start = static_cast<std::uint32_t>(vertices.size());
        const auto add = [&](Point p, float u, float v) {
            vertices.push_back({p, normal, {u,v}, {normal[1] == 0.F ? normal[2] : 1.F,0,-normal[0],1}});
        };
        add(a, 0.F, bottom);
        add(b, 0.F, top);
        add(c, 1.F, top);
        add(d, 1.F, bottom);
        indices.insert(indices.end(), {start,start+1,start+2,start,start+2,start+3});
    };
    // At y=0 the floor receives exactly the same projection and depth test as the character.
    constexpr Point up{0,1,0};
    quad({-radius,0,-radius},{-radius,0,radius},{radius,0,radius},{radius,0,-radius},0,1,up);
    constexpr float far_edge = 192.F;
    constexpr float rim = .02F;
    // Join the horizon to the four edges without a second surface under the grid.
    constexpr std::array<Point,4> corners{{
        {-radius,0,-radius}, {-radius,0,radius}, {radius,0,radius}, {radius,0,-radius}}};
    const auto outer = [](Point p) -> Point {
        return {p[0] * (far_edge / radius), 0, p[2] * (far_edge / radius)};
    };
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
        quad(a, outer(a), outer(b), b, rim, rim, up);
    }

    constexpr int segments = 48;
    const auto point = [](int i, float height) -> Point {
        const float angle = 2 * std::numbers::pi_v<float> * static_cast<float>(i % segments) / segments;
        return {far_edge * std::sin(angle),height,far_edge * std::cos(angle)};
    };
    for (int i = 0; i < segments; ++i) {
        const auto a = point(i,0);
        quad(point(i,-1),point(i,far_edge),point(i+1,far_edge),point(i+1,-1),rim,.96F,
             {-a[0] / far_edge, 0, -a[2] / far_edge});
    }
    quad({-far_edge,far_edge,-far_edge},{far_edge,far_edge,-far_edge},{far_edge,far_edge,far_edge},
         {-far_edge,far_edge,far_edge},.92F,.92F,{0,-1,0});

    std::array<CharacterSubmeshBuild,2> parts{};
    parts[0].index_count = 6;
    parts[1].first_index = 6;
    parts[1].index_count = static_cast<std::uint32_t>(indices.size()) - 6;
    parts[1].material_index = 1;
    if (!write_cooked_mesh_file(root / "stage.nanemesh", vertices, indices, parts, error)) return false;
    Json model{{"schema","nane.asset"},{"version",1},{"kind","model"},{"name","Studio stage"},
               {"mesh","stage.nanemesh"},{"generate_lods",false},
               {"geometry",{{"vertex_count",vertices.size()},{"index_count",indices.size()},
                            {"vertex_stride",cooked_mesh_vertex_stride},{"index_type","uint32"},{"primitive","triangles"}}}};
    for (const bool grid : {true, false}) {
        model["materials"] = Json::array();
        model["submeshes"] = Json::array();
        for (const auto& part : parts) {
            const std::string name = part.material_index == 0 ? (grid ? "ruler" : "plain") : "horizon";
            const std::string material = name + ".nanematerial.json";
            model["materials"].push_back(material);
            model["submeshes"].push_back({{"name",name},{"first_index",part.first_index},
                {"index_count",part.index_count},{"material_index",part.material_index},{"material",material}});
        }
        if (!(std::ofstream(root / stage_asset(grid)) << model)) {
            error = "Cannot write studio stage geometry.";
            return false;
        }
    }
    return true;
}

} // namespace nane::studio
