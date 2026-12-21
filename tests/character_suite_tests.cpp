#include "character_ai_bridge.hpp"
#include "character_gnm_head.hpp"
#include "character_package.hpp"
#include "imported_character.hpp"
#include "imported_publication.hpp"
#include "character_hair_motion.hpp"
#include "motion_matching.hpp"
#include "character_paint_projection.hpp"
#include "character_strand_groom.hpp"
#include "character_surface_picker.hpp"
#include "character_wardrobe.hpp"
#include "cooked_audio_asset.hpp"
#include "cooked_model_asset.hpp"
#include "cooked_texture_asset.hpp"
#include "game_ui_runtime.hpp"
#include "localization.hpp"
#include "native_asset_path.hpp"
#include "prefab_io.hpp"
#include "project_system.hpp"
#include "scene_document.hpp"
#include "skeletal_animation.hpp"
#include "studio_grid.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Json = nlohmann::json;

struct ScopedTempDir final {
    std::filesystem::path dir{};
    explicit ScopedTempDir(std::string_view prefix) {
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        dir = std::filesystem::temp_directory_path() /
            (std::string(prefix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~ScopedTempDir() noexcept {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(nane::extended_windows_path(dir), ec);
        }
    }
    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
};

#define NANE_EXPECT(cond, msg)                                                   \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> "    \
                      << (msg) << "\n";                                         \
            return false;                                                       \
        }                                                                       \
    } while (false)

bool test_studio_stage_assets() {
    ScopedTempDir tmp("nane_char_stage");
    std::string error;
    NANE_EXPECT(nane::studio::write_stage(tmp.dir, error), error);
    const auto model = nane::load_cooked_model_asset(tmp.dir, nane::studio::stage_asset(true));
    NANE_EXPECT(static_cast<bool>(model), model.error().message);
    const auto plain = nane::load_cooked_model_asset(tmp.dir, nane::studio::stage_asset(false));
    NANE_EXPECT(static_cast<bool>(plain), plain.error().message);
    const auto& scene = model.value();
    NANE_EXPECT(scene.submeshes.size() == 2 && scene.materials.size() == 2,
                "The studio stage must have a ruler and a separate horizon.");
    const auto& other = plain.value().materials;
    NANE_EXPECT(other.size() == 2 && other[0].base_color_texture != scene.materials[0].base_color_texture &&
                other[1].base_color_texture == scene.materials[1].base_color_texture,
                "Toggling the grid should replace only the floor texture.");
    for (const auto& layer : scene.materials) {
        NANE_EXPECT(layer.base_color_texture.has_value(), "Missing studio texture.");
        const auto texture = nane::load_cooked_texture_asset(tmp.dir, *layer.base_color_texture);
        NANE_EXPECT(static_cast<bool>(texture), texture.error().message);
        NANE_EXPECT(std::filesystem::is_regular_file(tmp.dir / texture.value().source_relative_path),
                    "The stage must contain both texture sources.");
    }
    return true;
}

bool test_non_destructive_handoff_and_foreign_fields() {
    ScopedTempDir tmp("nane_char_handoff");
    const std::filesystem::path pkg_path =
        nane::default_character_package_path(tmp.dir, "warden_test");

    // Step 1: Write foreign/future extension keys alongside base package
    nane::CharacterPackage initial = nane::make_default_character_package("warden_test", "Warden Test");
    initial.body.gender = nane::CharacterGender::female;
    initial.body.height_meters = 1.91F;
    initial.body.detail_tier = nane::CharacterDetailTier::high;
    initial.body.base_model = nane::CharacterBaseModel::ellis;
    initial.sculpt_strokes.push_back(nane::SculptStrokeRecord{
        .brush = nane::SculptBrushKind::inflate,
        .local_center = {0.0F, 1.45F, 0.09F},
        .displacement = {0.0F, 0.0F, 0.025F},
        .radius = 0.08F,
        .strength = 0.7F,
        .mirror_x = true,
    });
    initial.extra_root_json = R"({"custom_pipeline_tag":"studio_alpha","priority":42})";
    initial.extra_body_json = R"({"custom_scar_seed":991})";

    std::string err;
    NANE_EXPECT(nane::save_character_package_file(pkg_path, initial, err), err);

    // Step 2: Outfit tool loads, mutates ONLY wardrobe & paint, saves back
    nane::CharacterPackage outfit_pkg{};
    NANE_EXPECT(nane::load_character_package_file(pkg_path, outfit_pkg, err), err);
    outfit_pkg.wardrobe.top_style = nane::TopGarmentStyle::trench_coat;
    outfit_pkg.wardrobe.has_cape = true;
    outfit_pkg.paint_strokes.push_back(nane::CharacterPaintStroke{
        .target = nane::CharacterPaintTarget::outfit_primary,
        .mode = nane::CharacterPaintMode::metallic_accent,
        .uv = {0.5F, 0.5F},
        .radius = 0.08F,
        .hardness = 0.85F,
        .strength = 0.9F,
        .color = {0.95F, 0.82F, 0.25F, 1.0F},
    });
    NANE_EXPECT(nane::save_character_package_file(pkg_path, outfit_pkg, err), err);

    // Step 3: Act tool loads, appends EN+RU dialogue & voice settings, saves back
    nane::CharacterPackage act_pkg{};
    NANE_EXPECT(nane::load_character_package_file(pkg_path, act_pkg, err), err);
    act_pkg.voice.pitch_hz = 108.0F;
    act_pkg.acting.temperament = nane::CharacterTemperament::stern;
    act_pkg.dialogue.nodes.push_back(nane::DialogueNodeSpec{
        .id = "custom_ru",
        .speaker = "Guard",
        .text = "Hold the perimeter.",
        .text_ru = "Hold the perimeter, traveler.",
        .voice_clip_id = "custom_ru",
    });
    act_pkg.acting.motion_matching = true;
    NANE_EXPECT(nane::save_character_package_file(pkg_path, act_pkg, err), err);

    // Step 4: Char Gen reloads & verifies ZERO loss of any stage's data or foreign JSON keys
    nane::CharacterPackage roundtrip{};
    NANE_EXPECT(nane::load_character_package_file(pkg_path, roundtrip, err), err);
    NANE_EXPECT(roundtrip.body.detail_tier == initial.body.detail_tier &&
        roundtrip.body.base_model == initial.body.base_model, "Base model and tier must survive editor handoff");
    NANE_EXPECT(roundtrip.body.gender == nane::CharacterGender::female,
               "Gender must survive outfit+act round-trip");
    NANE_EXPECT(roundtrip.body.height_meters > 1.90F, "Height from gen must survive outfit+act");
    NANE_EXPECT(roundtrip.sculpt_strokes.size() == 1U, "Sculpt stroke must survive outfit+act");
    NANE_EXPECT(roundtrip.wardrobe.top_style == nane::TopGarmentStyle::trench_coat, "Outfit must survive act");
    NANE_EXPECT(roundtrip.wardrobe.has_cape, "Cape flag must survive act");
    NANE_EXPECT(roundtrip.paint_strokes.size() == 1U, "Paint stroke must survive act");
    NANE_EXPECT(roundtrip.acting.motion_matching, "Motion matching preference must persist");
    NANE_EXPECT(roundtrip.voice.pitch_hz < 110.0F, "Voice pitch must persist");
    NANE_EXPECT(roundtrip.acting.temperament == nane::CharacterTemperament::stern, "Temperament must persist");
    NANE_EXPECT(roundtrip.dialogue.nodes.size() >= 2U, "Dialogue nodes must persist");

    const Json root_extra = Json::parse(roundtrip.extra_root_json);
    const Json body_extra = Json::parse(roundtrip.extra_body_json);
    NANE_EXPECT(root_extra.value("custom_pipeline_tag", std::string{}) == "studio_alpha",
               "Foreign root JSON key must be preserved");
    NANE_EXPECT(body_extra.value("custom_scar_seed", 0) == 991,
               "Foreign body JSON key must be preserved");
    return true;
}

bool test_randomize_character_appearance() {
    ScopedTempDir tmp("nane_char_randomize");
    const auto path = nane::default_character_package_path(tmp.dir, "variant");
    auto pkg = nane::make_default_character_package("variant", "Variant");
    pkg.body.gender = nane::CharacterGender::female;
    pkg.body.archetype = nane::CharacterArchetype::veteran_wanderer;
    pkg.wardrobe.top_style = nane::TopGarmentStyle::hoodie;
    pkg.sculpt_strokes.emplace_back();
    pkg.paint_strokes.emplace_back();
    std::string error;
    constexpr std::uint64_t first_seed = 17ULL;
    constexpr std::uint64_t second_seed = first_seed + (1ULL << 32U);
    nane::randomize_character_appearance(pkg, first_seed);
    NANE_EXPECT(pkg.identity.seed == first_seed, "Store the seed used for this appearance");
    NANE_EXPECT(nane::save_character_package_file(path, pkg, error), error);
    const Json first = Json::parse(std::ifstream(path));

    nane::randomize_character_appearance(pkg, second_seed);
    NANE_EXPECT(pkg.body.face.jaw_width != first["body"]["face"]["jaw_width"].get<float>() &&
               pkg.body.shoulder_width != first["body"]["shoulder_width"].get<float>() &&
               pkg.wardrobe.groom.length != first["wardrobe"]["hair_length"].get<float>(),
               "Changing the upper seed bits must vary the face, build and groom");
    NANE_EXPECT(pkg.body.gender == nane::CharacterGender::female &&
               pkg.body.archetype == nane::CharacterArchetype::veteran_wanderer &&
               pkg.wardrobe.top_style == nane::TopGarmentStyle::hoodie &&
               pkg.sculpt_strokes.size() == 1 && pkg.paint_strokes.size() == 1,
               "Variation must preserve the chosen template, outfit and brush work");

    nane::randomize_character_appearance(pkg, first_seed);
    NANE_EXPECT(nane::save_character_package_file(path, pkg, error), error);
    NANE_EXPECT(Json::parse(std::ifstream(path)) == first, "Reapplying a seed must reproduce the saved variant");
    return true;
}

bool test_50_bone_mesh_sculpt_paint_raycast_and_occlusion() {
    nane::CharacterPackage nude = nane::make_default_character_package("nude_test", "Nude");
    nude.wardrobe.top_style = nane::TopGarmentStyle::none;
    nude.wardrobe.bottom_style = nane::BottomGarmentStyle::none;
    nude.wardrobe.footwear_style = nane::FootwearStyle::barefoot;
    nude.wardrobe.hair_style = nane::HairStyle::bald;
    nude.wardrobe.occlude_covered_body = true;

    const auto nude_mesh = nane::build_character_mesh(nude);
    NANE_EXPECT(nude_mesh.skeleton.bones.size() == nane::character_total_bone_count,
               "Skeleton must contain exactly 50 bones (38 body + 12 facial)");
    NANE_EXPECT(nude_mesh.vertices.size() == nude_mesh.skin_vertices.size(),
               "Skin vertices must match visual vertices");
    NANE_EXPECT(!nude_mesh.indices.empty(), "Procedural mesh must have triangles");

    // Clothes on -> body occlusion culls covered body vertices while adding garment meshes
    nane::CharacterPackage dressed = nude;
    dressed.wardrobe.top_style = nane::TopGarmentStyle::armor_cuirass;
    dressed.wardrobe.bottom_style = nane::BottomGarmentStyle::tactical_greaves;
    dressed.wardrobe.footwear_style = nane::FootwearStyle::greave_boots;
    dressed.wardrobe.occlude_covered_body = true;
    const auto occluded_mesh = nane::build_character_mesh(dressed);

    dressed.wardrobe.occlude_covered_body = false;
    const auto unoccluded_mesh = nane::build_character_mesh(dressed);
    NANE_EXPECT(occluded_mesh.indices.size() < unoccluded_mesh.indices.size(),
               "Covered body occlusion should reduce redundant inner triangles");

    // Raycast front-to-back onto torso must hit; aiming off into sky must miss
    const auto hit = nane::raycast_character_mesh(
        occluded_mesh, glm::vec3(0.0F, 1.15F, 2.5F), glm::vec3(0.0F, 0.0F, -1.0F));
    NANE_EXPECT(hit.hit, "Front ray toward torso should hit character");
    const auto miss = nane::raycast_character_mesh(
        occluded_mesh, glm::vec3(3.0F, 3.0F, 2.5F), glm::vec3(0.0F, 0.0F, -1.0F));
    NANE_EXPECT(!miss.hit, "Off-target ray must not hit character");

    // Paint stroke + texture baking
    dressed.paint_strokes.push_back(nane::CharacterPaintStroke{
        .target = nane::CharacterPaintTarget::outfit_primary,
        .mode = nane::CharacterPaintMode::color,
        .uv = hit.uv,
        .radius = 0.08F,
        .hardness = 0.9F,
        .strength = 1.0F,
        .color = {0.95F, 0.10F, 0.15F, 1.0F},
    });
    const auto textures = nane::bake_character_textures(dressed, occluded_mesh, 128U);
    NANE_EXPECT(textures.size() == occluded_mesh.submeshes.size(),
               "Each submesh must receive a baked PBR texture set");
    NANE_EXPECT(textures[0].base_color_rgba.size() == 128U * 128U * 4U,
               "Baked RGBA buffer size must match W*H*4");
    return true;
}

bool test_skin_paint_across_uv_seams() {
    nane::CharacterMeshBuildResult mesh;
    auto patch = [&](float world_x, float world_y, float u, float v) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned i = 0; i < 4; ++i) {
            const float x = float(i & 1), y = float(i >> 1);
            nane::CookedModelVertex vertex{};
            vertex.position = {world_x + x * 0.1F, world_y + y * 0.1F, 0.0F};
            vertex.texcoord = {u + x * 0.15F, 1.0F - (v + y * 0.2F)};
            mesh.vertices.push_back(vertex);
        }
        for (unsigned i : {0U, 1U, 2U, 2U, 1U, 3U}) mesh.indices.push_back(first + i);
    };
    patch(0.4F, 1, 0.15F, 0.3F);   // Wrist left of a UV seam.
    patch(0.5F, 1, 0.65F, 0.3F);   // Physically adjoining skin on a distant island.
    patch(0.4F, 0.1F, 0.305F, 0.3F); // Shin on the immediately adjacent UV island.
    patch(-0.5F, 1, 0.2F, 0.7F);   // Opposite wrist on an asymmetric chart.
    mesh.submeshes.push_back({.name = "skin", .paint_target = nane::CharacterPaintTarget::skin,
        .index_count = static_cast<std::uint32_t>(mesh.indices.size())});
    auto recipe = nane::make_default_character_package("seam", "Seam");
    const auto bake = [&] { return nane::bake_character_textures(recipe, mesh, 128).front(); };
    const auto clean = bake();
    auto changed = [&](const auto& image, float u, float v) {
        const auto off = (static_cast<unsigned>(v * 128) * 128 + static_cast<unsigned>(u * 128)) * 4;
        return !std::equal(image.base_color_rgba.begin() + off, image.base_color_rgba.begin() + off + 4,
            clean.base_color_rgba.begin() + off);
    };
    nane::CharacterPaintStroke brush{.target = nane::CharacterPaintTarget::skin, .uv = {0.285F, 0.4F},
        .radius = 0.07F, .hardness = 1, .strength = 1, .color = {0,1,0,1}};
    recipe.paint_strokes.push_back(brush);
    const auto legacy = bake();
    NANE_EXPECT(changed(legacy, 0.32F, 0.4F) && !changed(legacy, 0.67F, 0.4F),
        "Legacy UV brush must retain texture-space behavior");
    recipe.paint_strokes.back().skin_surface = nane::CharacterSkinPaintFootprint{{0.49F, 1.05F, 0}, 0.045F, false};
    const auto surface = bake();
    NANE_EXPECT(changed(surface, 0.285F, 0.4F) && changed(surface, 0.67F, 0.4F) &&
        !changed(surface, 0.32F, 0.4F) && !changed(surface, 0.215F, 0.8F),
        "A surface dab must cross its physical seam and spare the shin and opposite wrist");
    {
        constexpr unsigned size = 2048;
        const nane::CharacterPaintProjection portrait(mesh, mesh.submeshes.front(), recipe.paint_strokes, size);
        const unsigned wrist_x = static_cast<unsigned>(0.67F * size);
        const unsigned y = static_cast<unsigned>(0.4F * size);
        const auto candidates = portrait.candidates(wrist_x, y);
        NANE_EXPECT(candidates.size() == 1 && candidates.front() == 0 &&
            glm::length(portrait.offset(0, wrist_x, y, false)) < 0.045F &&
            portrait.candidates(static_cast<unsigned>(0.34F * size), y).empty(),
            "A 2K portrait bake must find the other side of the seam and exclude the distant shin");
    }
    recipe.paint_strokes.back().skin_surface->mirror_x = true;
    const auto mirrored = bake();
    NANE_EXPECT(changed(mirrored, 0.215F, 0.8F) && !changed(mirrored, 0.32F, 0.4F),
        "Surface mirroring must use character X on asymmetric UV charts");
    ScopedTempDir tmp("nane_skin_paint");
    std::string error;
    const auto path = tmp.dir / "seam.nanechar.json";
    NANE_EXPECT(nane::save_character_package_file(path, recipe, error), error);
    nane::CharacterPackage loaded;
    NANE_EXPECT(nane::load_character_package_file(path, loaded, error), error);
    NANE_EXPECT(loaded.paint_strokes.size() == 1 && loaded.paint_strokes[0].skin_surface &&
        loaded.paint_strokes[0].skin_surface->mirror_x &&
        loaded.paint_strokes[0].skin_surface->bind_center == glm::vec3(0.49F, 1.05F, 0) &&
        loaded.paint_strokes[0].skin_surface->radius_m == 0.045F, "Persist the skin projection in the native recipe");
    recipe = std::move(loaded);
    // A body morph moves both wrists in Y. The UV anchor must move with them.
    for (auto& vertex : mesh.vertices) vertex.position[1] += 0.7F;
    const auto morphed = bake();
    NANE_EXPECT(morphed.base_color_rgba == mirrored.base_color_rgba, "Follow a morphed surface after reopening");
    recipe.paint_strokes.back().mode = nane::CharacterPaintMode::erase;
    const auto erased = bake();
    NANE_EXPECT(erased.base_color_rgba == clean.base_color_rgba && erased.normal_rgba == clean.normal_rgba &&
        erased.metallic_roughness_rgba == clean.metallic_roughness_rgba, "Erasing clean skin must preserve its PBR maps");
    auto& top = recipe.paint_strokes.front();
    top.uv = glm::vec2(36.5F, 51.5F) / 128.0F;
    top.mode = nane::CharacterPaintMode::metallic_accent;
    auto scar = top;
    scar.mode = nane::CharacterPaintMode::scar;
    recipe.paint_strokes.push_back(scar);
    const auto marked = bake();
    auto erase = scar;
    erase.mode = nane::CharacterPaintMode::erase;
    recipe.paint_strokes.push_back(erase);
    const auto restored = bake();
    const std::size_t center = (51 * 128 + 36) * 4;
    const auto same_texel = [&](const auto& a, const auto& b) {
        return std::equal(a.begin() + center, a.begin() + center + 4, b.begin() + center);
    };
    NANE_EXPECT(!same_texel(marked.metallic_roughness_rgba, clean.metallic_roughness_rgba) &&
        same_texel(restored.metallic_roughness_rgba, clean.metallic_roughness_rgba) &&
        same_texel(restored.normal_rgba, clean.normal_rgba) && same_texel(restored.base_color_rgba, clean.base_color_rgba),
        "An opaque surface eraser must restore all procedural channels after overlapping strokes");
    return true;
}

bool test_animated_surface_picker() {
    nane::CharacterMeshBuildResult mesh;
    mesh.skeleton.bones.resize(2);
    // Two sheets traverse multiple spatial groups. Their depth order changes
    // under animation and the foreground triangles blend both joints.
    for (unsigned layer = 0; layer < 2; ++layer) {
        const auto start = static_cast<std::uint32_t>(mesh.indices.size());
        for (unsigned y = 0; y < 25; ++y) {
            for (unsigned x = 0; x < 45; ++x) {
                for (unsigned k = 0; k < 3; ++k) {
                    nane::CookedModelVertex vertex{};
                    vertex.position = {float(x) + float(k == 1), float(y) + float(k == 2), float(layer)};
                    vertex.texcoord = {float(k == 1), float(k == 2)};
                    mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
                    mesh.vertices.push_back(vertex);
                    nane::CookedSkinVertex skin;
                    const float weight = layer ? 0.25F * static_cast<float>(k + 1) : 0.0F;
                    skin.joints = {0, 1, 0, 0};
                    skin.weights = {1.0F - weight, weight, 0, 0};
                    mesh.skin_vertices.push_back(skin);
                }
            }
        }
        mesh.submeshes.push_back({.paint_target = layer ? nane::CharacterPaintTarget::outfit_primary :
            nane::CharacterPaintTarget::skin, .first_index = start,
            .index_count = static_cast<std::uint32_t>(mesh.indices.size()) - start});
    }
    nane::CharacterSurfacePicker picker;
    std::string error;
    NANE_EXPECT(picker.build(mesh, error), error);
    const glm::vec3 direction{0, 0, -1};
    const glm::vec3 origin{0.2F, 0.3F, 4.0F};
    auto anchor = picker.pick(origin, direction, {});
    NANE_EXPECT(anchor && anchor->visible.target == nane::CharacterPaintTarget::outfit_primary,
        "Bind pose must pick nearest material");
    NANE_EXPECT(glm::distance(anchor->bind_position, glm::vec3(0.2F, 0.3F, 1.0F)) < 1e-5F &&
        glm::distance(anchor->bind_normal, glm::vec3(0, 0, 1)) < 1e-5F, "Bind-space point and normal");
    for (float depth : {-4.0F, 0.5F}) {
        std::array<glm::mat4, 2> palette{glm::mat4(1), glm::mat4(1)};
        palette[1][0] = {0.7F, 0.12F, 0.06F, 0};
        palette[1][3] = {0.45F, -0.15F, depth, 1};
        auto deformed = mesh;
        for (std::size_t i = 0; i < deformed.vertices.size(); ++i) {
            const auto& p = mesh.vertices[i].position;
            const glm::vec4 v{p[0], p[1], p[2], 1};
            const float w = mesh.skin_vertices[i].weights[1];
            const auto world = (1.0F - w) * v + w * (palette[1] * v);
            deformed.vertices[i].position = {world.x, world.y, world.z};
        }
        const auto p = [&](std::uint32_t i) {
            const auto& pos = deformed.vertices[i].position;
            return glm::vec3(pos[0], pos[1], pos[2]);
        };
        const auto first = mesh.submeshes[1].first_index;
        const auto expected = 0.5F * p(first) + 0.2F * p(first + 1) + 0.3F * p(first + 2);
        NANE_EXPECT(glm::distance(anchor->anchor.position(palette), expected) < 1e-5F,
            "A pending stroke must follow each of its triangle's independently skinned corners");
        for (unsigned n = 0; n < 80; ++n) {
            const glm::vec3 from{float((n * 31) % 47) + 0.21F, float((n * 13) % 27) + 0.32F, 8};
            const auto truth = nane::raycast_character_mesh(deformed, from, direction);
            const auto picked = picker.pick(from, direction, palette);
            NANE_EXPECT(picked.has_value() == truth.hit, "Posed bounds must retain all visible faces");
            if (picked) {
                NANE_EXPECT(picked->visible.triangle_index == truth.triangle_index &&
                    picked->visible.target == truth.target && glm::distance(picked->visible.uv, truth.uv) < 1e-4F &&
                    glm::distance(picked->visible.position, truth.position) < 1e-4F &&
                    glm::distance(picked->anchor.position(palette), truth.position) < 1e-4F,
                    "Accelerated posed pick must agree with exhaustive deformed triangles");
            }
        }
        NANE_EXPECT(!picker.pick(origin, direction, std::span(palette).first(1)), "Reject mismatched palette");
    }
    mesh.indices.back() = UINT32_MAX;
    NANE_EXPECT(!picker.build(std::move(mesh), error) && !error.empty() && picker.pick(origin, direction, {}),
        "A malformed replacement must preserve the previously published surface");
    return true;
}

bool test_clips_facial_rig_and_bilingual_voice_synth() {
    nane::CharacterPackage pkg = nane::make_default_character_package("actor_test", "Actor");
    const auto mesh = nane::build_character_mesh(pkg);
    const auto clips = nane::generate_character_animation_clips(pkg, mesh.skeleton);
    NANE_EXPECT(clips.size() >= 12U, "Must generate all 12 procedural locomotion/gesture clips");

    // Facial rig deformation check: opening jaw changes bone 38 ("Jaw") skin matrix
    nane::SkeletonPose closed_pose{};
    nane::SkeletonPose open_pose{};
    nane::FacialPreviewParams f_closed{};
    nane::FacialPreviewParams f_open{};
    f_open.jaw_open = 1.0F;
    f_open.smile = 0.85F;
    nane::evaluate_character_preview_pose(mesh.skeleton, clips, "idle", 0.25F, f_closed, closed_pose);
    nane::evaluate_character_preview_pose(mesh.skeleton, clips, "idle", 0.25F, f_open, open_pose);
    const float diff = glm::length(
        glm::vec3(open_pose.model_space[38][3] - closed_pose.model_space[38][3])) +
        glm::length(open_pose.model_space[38][1] - closed_pose.model_space[38][1]);
    NANE_EXPECT(diff > 0.001F, "12-bone facial rig must measurably transform Jaw bone");

    // The editor's usual facial controls must reach linked OpenXR channels,
    // even when the original locomotion clip has only the body rig.
    auto extended = mesh.skeleton;
    const auto slot = extended.bones.size();
    extended.bones.emplace_back().name = "morph:jaw_drop";
    extended.bones.emplace_back().name = "morph:lip_corner_puller_l";
    nane::evaluate_character_preview_pose(extended, clips, "idle", .25F, f_open, open_pose);
    NANE_EXPECT(open_pose.skin_matrices[slot][3].x > .5F &&
                open_pose.skin_matrices[slot + 1][3].x > .5F, "Missing OpenXR expression");
    {
        ScopedTempDir tmp("studio_head_link");
        const auto package_path = tmp.dir / "characters/actor.nanechar.json";
        pkg.gnm_head = tmp.dir / "assets/actor.naneasset.json";
        const auto face_take = tmp.dir / "characters/motion/smile/take.naneanim";
        pkg.face_takes.push_back(face_take);
        pkg.gnm_knit_collar = false;
        pkg.gnm_two_view = true;
        pkg.morph_controls = {{slot, "jaw_drop", "Jaw", .37F, true},
                              {slot + 1, "lip_corner_puller_l", "Smile", .4F, false}};
        std::string error;
        nane::CharacterPackage restored;
        NANE_EXPECT(nane::save_character_package_file(package_path, pkg, error) &&
                    nane::load_character_package_file(package_path, restored, error), error);
        NANE_EXPECT(restored.gnm_head.lexically_normal() == pkg.gnm_head.lexically_normal() &&
                    restored.face_takes == pkg.face_takes &&
                    !restored.gnm_knit_collar && restored.gnm_two_view && restored.morph_controls.size() == 1 &&
                    restored.morph_controls[0].name == "jaw_drop" &&
                    restored.morph_controls[0].value == .37F, "Character lost its linked head or saved transient weights");
        nane::AnimationClip capture;
        capture.name = "smile";
        capture.duration_seconds = 1.F;
        capture.ticks_per_second = 30.F;
        for (const auto* name : {"morph:jaw_drop", "morph:lip_corner_puller_l"}) {
            auto& track = capture.tracks.emplace_back();
            track.bone_name = name;
            track.bone_index = -1;
            track.translations = {{0.F, glm::vec3(0.F)}, {1.F, glm::vec3(.8F, 0.F, 0.F)}};
        }
        std::filesystem::create_directories(face_take.parent_path());
        nane::AnimationClip bound;
        NANE_EXPECT(nane::write_cooked_anim_file(face_take, capture, error) &&
                    nane::read_face_take(face_take, bound, error) && nane::bind_face_take(extended, bound, error), error);
        NANE_EXPECT(bound.tracks[0].bone_index == static_cast<int>(slot) &&
                    bound.tracks[1].translations.back().value.x == .8F, "OpenXR take lost channel binding");
        NANE_EXPECT(nane::read_face_take(face_take, bound, error) && nane::bind_face_take(mesh.skeleton, bound, error), error);
        NANE_EXPECT(bound.tracks.front().bone_name == "Jaw" && bound.tracks.front().rotations.size() == 2 &&
                    glm::length(bound.tracks.front().rotations[0].value - bound.tracks.front().rotations[1].value) > .01F,
                    "OpenXR take did not animate the Studio jaw");
        capture.tracks.back().translations.back().time = .75F;
        NANE_EXPECT(nane::write_cooked_anim_file(face_take, capture, error) &&
                    !nane::read_face_take(face_take, bound, error), "Accepted desynchronized face channels");
    }

    // Bilingual EN + RU formant synthesis
    const auto speech_en = nane::synthesize_dialogue_speech(
        "en_line", "Welcome to the bunker, ranger!", pkg.voice, mesh.skeleton, 42ULL);
    const auto speech_ru = nane::synthesize_dialogue_speech(
        "ru_line", "Hello, traveler! \u0410\u043E\u0423", pkg.voice, mesh.skeleton, 42ULL);
    NANE_EXPECT(!speech_en.mono_pcm.empty() && !speech_en.visemes.empty(),
               "EN synthesis must generate PCM samples and visemes");
    NANE_EXPECT(!speech_ru.mono_pcm.empty() && !speech_ru.visemes.empty(),
               "RU Cyrillic synthesis must generate PCM samples and visemes");
    return true;
}

bool test_offline_ai_and_full_cook_roundtrip() {
    ScopedTempDir tmp("nane_char_cook_rt");
    // Exercise both staging and ordinary runtime loads of published texture paths past MAX_PATH.
    auto project_dir = tmp.dir / "worldbuilding-team/production/characters/gallery-iteration";
    if (project_dir.native().size() < 190U) {
        project_dir /= std::string(190U - project_dir.native().size(), 'p');
    }

    nane::CharacterPackage pkg = nane::make_default_character_package("cyrus", "Cyrus");

    nane::OllamaBridgeConfig cfg{};
    cfg.enable_network = false; // Deterministic offline AI check
    nane::CharacterAiGenerationResult r1{}, r2{}, r3{};
    NANE_EXPECT(nane::ai_generate_body_spec("tall athletic hunter", 77ULL, cfg, pkg, r1), r1.diagnostic);
    NANE_EXPECT(nane::ai_generate_outfit_spec("dark leather coat with steel pauldrons and cape", 77ULL, cfg, pkg, r2), r2.diagnostic);
    NANE_EXPECT(nane::ai_generate_acting_spec("stern veteran russian guard", 77ULL, cfg, pkg, r3), r3.diagnostic);
    NANE_EXPECT(r1.used_fallback && r2.used_fallback && r3.used_fallback,
               "Offline mode should deterministically succeed via fallback");

    nane::CharacterCookOptions opts{};
    opts.texture_resolution = 128U; // Fast CI verification bake
    opts.verify_before_publish = true;
    pkg.acting.motion_matching = true;
    nane::CharacterCookReport report{};
    std::string err;
    NANE_EXPECT(nane::cook_character_package_to_project(pkg, project_dir, opts, report, err), err);
    NANE_EXPECT(report.cooked_file_count >= 15U, "Must publish complete set of cooked assets");

    const std::filesystem::path asset_root = project_dir / "assets";
    const auto model_res = nane::load_cooked_model_asset(asset_root, report.model_asset_relative);
    NANE_EXPECT(static_cast<bool>(model_res), model_res.error().message);
    NANE_EXPECT(model_res.value().skeleton.bones.size() == nane::character_total_bone_count,
               "Cooked model asset must reload 50-bone skeleton");
    NANE_EXPECT(model_res.value().animations.size() >= 12U,
               "Cooked model asset must reload >= 12 animation clips");

    nane::ImportedCharacter imported;
    const auto model_path = asset_root / report.model_asset_relative;
    NANE_EXPECT(imported.load(model_path, err), err);
    NANE_EXPECT(imported.root == std::filesystem::absolute(asset_root).lexically_normal() &&
                imported.model == report.model_asset_relative.generic_string() &&
                imported.vertex_count == model_res.value().vertices.size() &&
                imported.triangle_count == model_res.value().indices.size() / 3U &&
                imported.skeleton.bones.size() == model_res.value().skeleton.bones.size() &&
                imported.materials.size() == model_res.value().materials.size() &&
                imported.clips.size() == model_res.value().animations.size(),
                "Editor import must use the original cooked model, including nested asset paths");
    NANE_EXPECT(!nane::ImportedCharacter::accepts("hero.nanechar.json") &&
                nane::ImportedCharacter::accepts("hero.NANEASSET.JSON") &&
                !std::filesystem::exists(imported.pose_path),
                "Import must distinguish editable packages and never write during open");
    {
        nane::SkeletonPose pose{};
        pose.bone_count = 2U;
        pose.local[0].translation.x = .15F;
        pose.local[1].translation.x = .25F;
        imported.controls = {{0, "left", "Left", .8F, false}, {1, "right", "Right", .7F, true}};
        imported.apply_controls(pose);
        NANE_EXPECT(pose.local[0].translation.x == .15F && pose.local[1].translation.x == .7F,
                    "Only pinned weights can override an animation");
        NANE_EXPECT(imported.save_pose(err), err);
        NANE_EXPECT(imported.pose_path != model_path && std::filesystem::exists(imported.pose_path) &&
                    nane::load_cooked_model_asset(asset_root, report.model_asset_relative),
                    "Saving a pose must leave the cooked model readable");
        std::filesystem::remove(imported.pose_path);
    }

    const auto& loaded_clips = model_res.value().animations;
    NANE_EXPECT(std::count_if(loaded_clips.begin(), loaded_clips.end(), [](const auto& c) {
        return !c.motion_frames.empty();
    }) == 5, "Cook must index idle, walk, run and both turn cycles");
    nane::MotionMatchingPlayer player;
    nane::SkeletonPose scratch{}, matched_pose{};
    const auto matches = [&](float speed, float turn, std::string_view name) {
        for (int i = 0; i < 30; ++i) {
            if (!nane::evaluate_motion_matching(model_res.value().skeleton, loaded_clips,
                    {{0.0F, speed}, turn}, 1.0F / 60.0F, true, player, scratch, matched_pose)) return false;
        }
        return loaded_clips[player.clip_index].name == name;
    };
    NANE_EXPECT(matches(0.0F, 0.0F, "idle") && matches(pkg.acting.walk_speed_mps, 0.0F, "walk") &&
               matches(pkg.acting.run_speed_mps, 0.0F, "run") && matches(0.0F, -1.57F, "turn_left") &&
               matches(0.0F, 1.57F, "turn_right"), "Cooked motion database must follow speed and heading");
    const std::filesystem::path tex_dir =
        asset_root / "characters" / report.character_slug / "textures";
    std::error_code tex_ec;
    std::size_t loaded_textures = 0U;
    NANE_EXPECT(std::filesystem::exists(tex_dir, tex_ec), "Baked character texture dir missing");
    for (const auto& entry : std::filesystem::directory_iterator(tex_dir, tex_ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::filesystem::path rel =
            entry.path().lexically_relative(asset_root);
        const auto tex_res = nane::load_cooked_texture_asset(asset_root, rel);
        NANE_EXPECT(static_cast<bool>(tex_res), tex_res.error().message);
        NANE_EXPECT(!tex_res.value().source_relative_path.empty(),
                   "Decoded texture source relative path must be non-empty");
        ++loaded_textures;
    }
    NANE_EXPECT(loaded_textures >= 3U, "At least skin base_color/normal/metallic_roughness must decode");

    nane::GameUiRuntime ui_rt;
    NANE_EXPECT(ui_rt.load_dialogue_file(asset_root / report.dialogue_relative, &err), err);

    nane::LocalizationSystem loc;
    NANE_EXPECT(loc.load_file(asset_root / report.loc_en_relative, &err), err);
    NANE_EXPECT(loc.load_file(asset_root / report.loc_ru_relative, &err), err);

    NANE_EXPECT(!report.audio_assets_relative.empty(), "At least one voice clip must be baked");
    nane::CookedAudioAsset audio_asset{};
    NANE_EXPECT(nane::load_cooked_audio_asset(
        asset_root, report.audio_assets_relative.front().generic_string(), audio_asset, err), err);

    nane::SceneDocument npc_scene, player_scene;
    nane::PrefabInstantiateResult p_res{};
    NANE_EXPECT(nane::instantiate_prefab_file(
        npc_scene, asset_root, report.npc_prefab_relative.generic_string(),
        nane::PrefabInstantiateOptions{}, p_res, err), err);
    NANE_EXPECT(nane::instantiate_prefab_file(
        player_scene, asset_root, report.player_prefab_relative.generic_string(),
        nane::PrefabInstantiateOptions{}, p_res, err), err);
    NANE_EXPECT(npc_scene.animators().size() == 1 && player_scene.animators().size() == 1 &&
               npc_scene.animators().values().front().mode == nane::AnimatorBlendMode::motion_matching &&
               player_scene.animators().values().front().mode == nane::AnimatorBlendMode::motion_matching,
               "Exported playable and NPC prefabs must select motion matching");
    const auto source = asset_root / report.model_asset_relative.parent_path() / "source" /
        (report.character_slug + ".nanechar.json");
    const auto original_name = pkg.identity.display_name;
    pkg.identity.display_name = "Revised character";
    std::ifstream locked_translation(asset_root / report.loc_ru_relative);
    nane::CharacterCookReport failed;
    NANE_EXPECT(locked_translation.is_open() &&
        !nane::cook_character_package_to_project(pkg, project_dir, opts, failed, err),
        "A locked localization must reject the complete cook.");
    locked_translation.close();
    nane::CharacterPackage restored;
    NANE_EXPECT(failed.model_asset_relative.empty() && nane::load_character_package_file(source, restored, err) &&
        restored.identity.display_name == original_name && nane::verify_cooked_character_outputs(project_dir, report, err),
        "A failed sidecar update must restore the complete previous character.");

    namespace fs = std::filesystem;
    const auto editable = project_dir/"characters/cyrus.nanechar.json";
    const auto extra = model_path.parent_path()/"authored.txt";
    std::ofstream(extra) << "keep";
    auto save = nane::CharacterCookOptions::model_only();
    save.texture_resolution = 128U;
    nane::CharacterCookReport updated;
    NANE_EXPECT(nane::save_character_to_project(editable, pkg, project_dir, save, updated, err), err);
    NANE_EXPECT(updated.model_asset_relative == report.model_asset_relative &&
                updated.animation_clips_relative == report.animation_clips_relative &&
                updated.dialogue_relative.empty() && updated.audio_assets_relative.empty() &&
                updated.npc_prefab_relative.empty() && fs::exists(extra) &&
                nane::load_character_package_file(source, restored, err) &&
                restored.identity.display_name == pkg.identity.display_name &&
                nane::verify_cooked_character_outputs(project_dir, updated, err),
                "Save must refresh the playable model and retain unrelated authoring files.");
    std::ifstream lock_document(editable);
    pkg.identity.display_name = "Unpublished";
    NANE_EXPECT(lock_document.is_open() &&
                !nane::save_character_to_project(editable, pkg, project_dir, save, failed, err),
                "A locked document must reject the complete save.");
    lock_document.close();
    for (const auto& file : {editable,source}) {
        NANE_EXPECT(nane::load_character_package_file(file, restored, err) &&
                    restored.identity.display_name == "Revised character",
                    "Failed save must roll back both source and model snapshot.");
    }

    // Exercise a different project's imported character with embedded clips,
    // nested materials and texture paths. Use the runtime loader at the scene path.
    const auto assets = tmp.dir/"other/assets";
    const auto live = assets/"cast/cyrus.naneasset.json";
    const auto revision = live.parent_path()/"_studio_versions/cyrus/revision";
    fs::create_directories(assets);
    fs::copy(nane::extended_windows_path(model_path.parent_path()),live.parent_path(),fs::copy_options::recursive);
    fs::create_directories(revision.parent_path());
    fs::copy(nane::extended_windows_path(model_path.parent_path()),revision,fs::copy_options::recursive);
    const auto before = Json::parse(std::ifstream(live));
    const Json empty = Json::object();
    Json profile = {{"active","_studio_versions/cyrus/revision/cyrus.naneasset.json"},
                    {"history",Json::array({""})}};
    nane::publish_imported_model(assets,live,empty,profile);
    const auto published = Json::parse(std::ifstream(live));
    const auto loaded = nane::load_cooked_model_asset(assets,"cast/cyrus.naneasset.json");
    NANE_EXPECT(loaded && loaded.value().animations.size() == updated.animation_clips_relative.size() &&
                published.at("mesh") != before.at("mesh") &&
                profile["history"][0] == profile["original_model"] &&
                fs::exists(live.parent_path()/profile.at("original_model").get<std::string>()),
                "The same scene path must resolve the new model, clips and reversible source.");
    auto undo = profile;
    undo["active"] = profile["original_model"];
    std::ifstream lock_profile(live.parent_path()/"cyrus.studio.json");
    bool rejected = false;
    try { nane::publish_imported_model(assets,live,profile,undo); }
    catch (const std::exception&) { rejected = true; }
    NANE_EXPECT(lock_profile.is_open() && rejected && Json::parse(std::ifstream(live)) == published,
                "A locked profile must never leave a different model active in game.");
    lock_profile.close();
    nane::publish_imported_model(assets,live,profile,undo);
    NANE_EXPECT(Json::parse(std::ifstream(live)) == before && fs::exists(live.parent_path()/"authored.txt"),
                "Restoring a character must restore the original scene asset and preserve siblings.");
    return true;
}

bool test_female_and_male_templates_morphs_and_ai() {
    auto make_base = [](const nane::CharacterGender g, const char* slug) {
        nane::CharacterPackage pkg = nane::make_default_character_package(slug, slug);
        pkg.body.gender = g;
        pkg.body.height_meters = 1.75F;
        pkg.body.shoulder_width = 0.50F;
        pkg.body.waist_width = 0.50F;
        pkg.body.hip_width = 0.50F;
        pkg.body.musculature = 0.45F;
        pkg.body.body_fat = 0.20F;
        return pkg;
    };

    const auto female_pkg = make_base(nane::CharacterGender::female, "female_base");
    const auto male_pkg = make_base(nane::CharacterGender::male, "male_base");
    const auto female_mesh = nane::build_character_mesh(female_pkg);
    const auto male_mesh = nane::build_character_mesh(male_pkg);

    NANE_EXPECT(female_mesh.vertices.size() >= 12000U, "Female anatomical base must be high-detail");
    NANE_EXPECT(male_mesh.vertices.size() >= 12000U, "Male anatomical base must be high-detail");
    NANE_EXPECT(female_mesh.bounds_min.y >= -0.005F && female_mesh.bounds_min.y <= 0.025F,
               "Female soles must sit cleanly on ground Y~0");
    NANE_EXPECT(male_mesh.bounds_min.y >= -0.005F && male_mesh.bounds_min.y <= 0.025F,
               "Male soles must sit cleanly on ground Y~0");

    auto verify_weights = [](const nane::CharacterMeshBuildResult& m) -> bool {
        for (const auto& sv : m.skin_vertices) {
            float sum = 0.0F;
            for (std::size_t k = 0U; k < 4U; ++k) {
                if (sv.joints[k] >= nane::character_total_bone_count) {
                    return false;
                }
                sum += sv.weights[k];
            }
            if (sum < 0.99F || sum > 1.01F) {
                return false;
            }
        }
        return true;
    };
    NANE_EXPECT(verify_weights(female_mesh), "Female skin weights must be normalized < 50");
    NANE_EXPECT(verify_weights(male_mesh), "Male skin weights must be normalized < 50");

    const std::size_t min_v = (std::min)(female_mesh.vertices.size(), male_mesh.vertices.size());
    float max_diff = 0.0F;
    for (std::size_t i = 0U; i < min_v; ++i) {
        const auto& a = female_mesh.vertices[i].position;
        const auto& b = male_mesh.vertices[i].position;
        const float d = std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
        max_diff = (std::max)(max_diff, d);
    }
    NANE_EXPECT(max_diff > 0.010F, "Female and male templates must produce distinct anatomical silhouettes");

    // Verify morph slider sensitivity
    auto musc_pkg = male_pkg;
    musc_pkg.body.musculature = 1.0F;
    musc_pkg.body.height_meters = 1.92F;
    musc_pkg.body.face.jaw_width = 1.0F;
    const auto musc_mesh = nane::build_character_mesh(musc_pkg);
    NANE_EXPECT(musc_mesh.bounds_max.y > male_mesh.bounds_max.y + 0.10F,
               "Height scaling must resize character bounds accurately");

    // Verify EN + RU offline female inference and full cook round-trip
    for (const char* prompt : {"young female ranger, emerald eyes", "\u043C\u043E\u043B\u043E\u0434\u0430\u044F \u0434\u0435\u0432\u0443\u0448\u043A\u0430 \u043B\u0443\u0447\u043D\u0438\u0446\u0430"}) {
        nane::CharacterPackage ai_pkg = nane::make_default_character_package("lyra", "Lyra");
        nane::OllamaBridgeConfig cfg{};
        cfg.enable_network = false;
        nane::CharacterAiGenerationResult bres{}, ares{};
        NANE_EXPECT(nane::ai_generate_body_spec(prompt, 101ULL, cfg, ai_pkg, bres), bres.diagnostic);
        NANE_EXPECT(ai_pkg.body.gender == nane::CharacterGender::female,
                   "EN/RU female prompt must infer CharacterGender::female");
        NANE_EXPECT(nane::ai_generate_acting_spec("cheerful agile scout", 101ULL, cfg, ai_pkg, ares), ares.diagnostic);
        NANE_EXPECT(ai_pkg.voice.pitch_hz >= 170.0F,
                   "Female acting preset should keep feminine voice pitch range");

        ScopedTempDir tmp("nane_char_female_cook");
        nane::CharacterCookOptions opts{};
        opts.texture_resolution = 128U;
        nane::CharacterCookReport report{};
        std::string err;
        NANE_EXPECT(nane::cook_character_package_to_project(ai_pkg, tmp.dir, opts, report, err), err);
        const auto reloaded = nane::load_cooked_model_asset(tmp.dir / "assets", report.model_asset_relative);
        NANE_EXPECT(static_cast<bool>(reloaded), reloaded.error().message);
        NANE_EXPECT(reloaded.value().vertices.size() >= 12000U,
                   "Cooked female character must reload full high-detail geometry");
    }

    return true;
}

bool test_groom_root_masks_controls_and_region_stability() {
    // Deliberately include triangles in front of the forehead and on the ear,
    // plus one crossing the hairline: triangle-level filtering is insufficient.
    const std::array<glm::vec3, 15U> positions{{
        {-0.05F, 1.71F, -0.04F}, {0.0F, 1.72F, 0.04F}, {0.05F, 1.71F, -0.04F},
        {-0.025F, 1.60F, 0.095F}, {0.025F, 1.60F, 0.095F}, {0.0F, 1.63F, 0.095F},
        {-0.025F, 1.66F, 0.085F}, {0.025F, 1.66F, 0.085F}, {0.0F, 1.71F, 0.085F},
        {0.080F, 1.61F, -0.01F}, {0.080F, 1.61F, 0.01F}, {0.080F, 1.63F, 0.0F},
        {0.012F, 1.64F, 0.09F}, {0.030F, 1.645F, 0.087F}, {0.052F, 1.638F, 0.080F},
    }};
    std::array<nane::CookedSkinVertex, positions.size()> skin{};
    for (auto& sk : skin) {
        sk.joints = {6U, 0U, 0U, 0U};
        sk.weights = {1.0F, 0.0F, 0.0F, 0.0F};
    }
    nane::CharacterGroomInputs in{};
    in.head_center = {0.0F, 1.60F, 0.0F};
    in.neck_center = {0.0F, 1.49F, 0.0F};
    in.eye_l = {0.03F, 1.62F, 0.08F};
    in.eye_r = {-0.03F, 1.62F, 0.08F};
    in.crown_y = 1.72F;
    in.chin_y = 1.49F;
    in.body_positions.assign(positions.begin(), positions.end());
    in.body_skin.assign(skin.begin(), skin.end());
    NANE_EXPECT(nane::character_scalp_growth_weight({0.08F, 1.61F, 0.03F}, in.gender,
        in.head_center, in.eye_l.y, in.neck_center.y, in.head_scale) == 0.0F,
        "Anterior ear surface must not receive scalp roots");
    const auto growth = [&](float y, float z) {
        return nane::character_scalp_growth_weight({0.05F, in.eye_l.y + y, z}, in.gender,
            in.head_center, in.eye_l.y, in.neck_center.y, in.head_scale);
    };
    NANE_EXPECT(growth(-0.080F, -0.06F) == 0.F && growth(-0.040F, -0.016F) == 0.F,
        "Keep the neck and skin behind the earlobe clear");
    NANE_EXPECT(growth(-0.040F, -0.078F) > 0.99F && growth(0.002F, 0.036F) > 0.99F,
        "Preserve the lower occiput and the sideburn in front of the ear");
    in.scalp_triangles = {{65535U, 1U, 2U}, {0U, 0U, 0U}, {0U, 1U, 2U},
        {3U, 4U, 5U}, {6U, 7U, 8U}, {9U, 10U, 11U}};
    in.landmark_chains[4] = {12U, 13U, 14U};
    const auto full = nane::build_character_strand_groom_mesh(in);
    NANE_EXPECT(full.scalp_strand_count > 500U, "Valid scalp must retain coverage");
    NANE_EXPECT(full.brow_strand_count > 0U, "Fixture must exercise facial groom stability");
    constexpr std::size_t vertices_per_strand = 12U; // Short crop: five segments.
    for (std::uint32_t strand = 0U; strand < full.scalp_strand_count; ++strand) {
        const std::size_t first = static_cast<std::size_t>(strand) * vertices_per_strand;
        const auto center_at = [&](const std::size_t point) {
            const auto& a = full.vertices[first + point * 2U].position;
            const auto& b = full.vertices[first + point * 2U + 1U].position;
            return 0.5F * (glm::vec3(a[0], a[1], a[2]) + glm::vec3(b[0], b[1], b[2]));
        };
        const glm::vec3 root = center_at(0U);
        NANE_EXPECT(root.y > 1.673F, "No scalp roots may appear on forehead or ear triangles");
        if (root.z > 0.08F) {
            NANE_EXPECT(root.y >= 1.674F, "Hairline-crossing triangles must be masked per follicle");
        }
        for (std::size_t k = 1U; k < 6U; ++k) {
            const float len = glm::length(center_at(k) - center_at(k - 1U));
            NANE_EXPECT(std::isfinite(len) && len <= 0.0601F, "No invalid or stretched scalp segments");
        }
    }
    for (const auto index : full.indices) {
        NANE_EXPECT(index < full.vertices.size(), "Groom indices must remain in bounds");
    }
    in.settings.density = 0.25F;
    const auto sparse = nane::build_character_strand_groom_mesh(in);
    NANE_EXPECT(sparse.scalp_strand_count < full.scalp_strand_count / 2U,
        "Density control must reduce actual geometry cost");
    NANE_EXPECT(sparse.brow_strand_count == full.brow_strand_count, "Scalp budget must not affect brows");
    const std::size_t full_face = static_cast<std::size_t>(full.scalp_strand_count) * vertices_per_strand;
    const std::size_t sparse_face = static_cast<std::size_t>(sparse.scalp_strand_count) * vertices_per_strand;
    NANE_EXPECT(full.vertices.size() - full_face == sparse.vertices.size() - sparse_face,
        "Facial geometry must be independent of scalp density");
    for (std::size_t i = 0U; i < full.vertices.size() - full_face; ++i) {
        NANE_EXPECT(full.vertices[full_face + i].position == sparse.vertices[sparse_face + i].position,
            "Changing scalp density must not rerandomize eyebrows");
    }
    in.scalp_triangles = {{3U, 4U, 5U}, {9U, 10U, 11U}};
    const auto forbidden = nane::build_character_strand_groom_mesh(in);
    NANE_EXPECT(forbidden.scalp_strand_count == 0U, "No fallback may populate forbidden scalp zones");

    const glm::vec3 natural_color{0.19F, 0.13F, 0.09F};
    const auto natural = nane::bake_character_strand_groom_textures(in, natural_color, 0.F, {}, 64, 64);
    in.settings.tip_color_srgb = {0.12F, 0.75F, 1.F};
    in.settings.tip_dye_strength = 1.F;
    in.settings.tip_dye_start = 0.6F;
    const auto dyed = nane::bake_character_strand_groom_textures(in, natural_color, 0.F, {}, 64, 64);
    for (unsigned y = 0; y < 64U; ++y) {
        for (unsigned x = 0; x < 64U; ++x) {
            const auto b = (y * 64U + x) * 4U;
            if (y < 38U || x >= 45U) {
                NANE_EXPECT(std::equal(natural.base_color_rgba.begin() + b, natural.base_color_rgba.begin() + b + 4,
                    dyed.base_color_rgba.begin() + b), "Tip dye must preserve roots, brows, lashes and beard");
            } else if (y == 63U) {
                NANE_EXPECT(dyed.base_color_rgba[b + 2] > natural.base_color_rgba[b + 2] + 100,
                    "Dyed scalp tips must pick up the authored pigment");
            }
        }
    }
    NANE_EXPECT(natural.metallic_roughness_rgba == dyed.metallic_roughness_rgba,
        "Coloring the tips must preserve the cuticle roughness and groom AO");

    auto pkg = nane::make_default_character_package("groom_controls", "Groom Controls");
    pkg.wardrobe.groom = {0.4F, 1.2F, 0.8F, 0.7F, 0.0F, -0.5F};
    pkg.wardrobe.groom.physics = true;
    pkg.wardrobe.groom.tip_color_srgb = in.settings.tip_color_srgb;
    pkg.wardrobe.groom.tip_dye_strength = 1.F;
    pkg.wardrobe.groom.tip_dye_start = 0.6F;
    ScopedTempDir tmp("nane_groom_controls");
    std::string error;
    const auto path = tmp.dir / "groom.nanechar.json";
    NANE_EXPECT(nane::save_character_package_file(path, pkg, error), error);
    nane::CharacterPackage loaded{};
    NANE_EXPECT(nane::load_character_package_file(path, loaded, error), error);
    const auto& g = loaded.wardrobe.groom;
    NANE_EXPECT(g.density == 0.4F && g.length == 1.2F && g.width == 0.8F &&
        g.clumping == 0.7F && g.flyaways == 0.0F && g.part == -0.5F &&
        g.physics && g.tip_color_srgb == in.settings.tip_color_srgb && g.tip_dye_strength == 1.F && g.tip_dye_start == 0.6F,
        "All groom controls must survive save/load");
    loaded.wardrobe.groom = {std::numeric_limits<float>::quiet_NaN(), 100.0F, -1.0F,
        std::numeric_limits<float>::infinity(), -5.0F, 50.0F};
    nane::sanitize_character_package(loaded);
    const auto& clean = loaded.wardrobe.groom;
    NANE_EXPECT(clean.density == 1.0F && clean.length == 1.4F && clean.width == 0.5F &&
        clean.clumping == 0.35F && clean.flyaways == 0.0F && clean.part == 1.0F,
        "Nonfinite/out-of-range groom controls must remain bounded");

    // A deliberately broad cranium exposes the old inscribed-ellipsoid penetration.
    std::vector<glm::vec3> sphere_positions;
    std::vector<nane::CookedSkinVertex> sphere_skin;
    constexpr std::uint16_t longitude_count = 32U;
    constexpr std::uint16_t latitude_count = 20U;
    const glm::vec3 sphere_center(0.0F, 1.62F, 0.0F);
    const glm::vec3 sphere_radii(0.10F, 0.10F, 0.12F);
    in.scalp_triangles.clear();
    for (std::uint16_t lat = 0U; lat <= latitude_count; ++lat) {
        const float theta = 3.14159265F * static_cast<float>(lat) / latitude_count;
        for (std::uint16_t lon = 0U; lon < longitude_count; ++lon) {
            const float phi = 6.2831853F * static_cast<float>(lon) / longitude_count;
            sphere_positions.push_back(sphere_center + sphere_radii *
                glm::vec3(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)));
            sphere_skin.push_back(skin[0]);
            if (lat < latitude_count) {
                const auto a = static_cast<std::uint16_t>(lat * longitude_count + lon);
                const auto b = static_cast<std::uint16_t>(lat * longitude_count + (lon + 1U) % longitude_count);
                const auto c = static_cast<std::uint16_t>(a + longitude_count);
                const auto d = static_cast<std::uint16_t>(b + longitude_count);
                in.scalp_triangles.push_back({a, b, c});
                in.scalp_triangles.push_back({b, d, c});
            }
        }
    }
    in.head_triangles = in.scalp_triangles;
    in.body_positions = sphere_positions;
    in.body_skin = sphere_skin;
    in.landmark_chains = {};
    in.settings.density = 0.15F;
    in.settings.physics = true;
    for (const auto style : {nane::HairStyle::short_crop, nane::HairStyle::bob,
                            nane::HairStyle::ponytail, nane::HairStyle::spiky, nane::HairStyle::mohawk}) {
        in.hair_style = style;
        const auto groom = nane::build_character_strand_groom_mesh(in);
        NANE_EXPECT(groom.scalp_strand_count > 0U, "Each scalp style must generate on a closed surface");
        for (std::size_t i = 0U; i + 1U < groom.vertices.size(); i += 2U) {
            const auto& a = groom.vertices[i];
            const auto& b = groom.vertices[i + 1U];
            const glm::vec3 p = 0.5F * (glm::vec3(a.position[0], a.position[1], a.position[2]) +
                glm::vec3(b.position[0], b.position[1], b.position[2]));
            NANE_EXPECT(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z), "All groom points must be finite");
            if (style != nane::HairStyle::bob && style != nane::HairStyle::ponytail && a.texcoord[1] < 0.97F) {
                const bool in_face_aperture = p.z > in.eye_l.z - 0.024F &&
                    p.y < in.eye_l.y + 0.020F && p.y > in.eye_l.y - 0.088F && std::abs(p.x) < 0.066F;
                NANE_EXPECT(!in_face_aperture, "Short styles must not sprout projected locks on the cheeks");
            }
            if (a.texcoord[1] < 0.97F && p.y > in.eye_l.y + 0.05F) {
                // The faceted test ellipsoid encloses a concentric 0.992-scale ellipsoid.
                // Include both ribbon edges, their chords and the worst spring displacement.
                for (std::size_t edge = i; edge <= i + 1; ++edge) {
                    const auto& end = groom.vertices[edge].position;
                    const auto& start = groom.vertices[edge - 2].position;
                    const auto travel = [&](std::size_t vi) {
                        float w = 0.F;
                        const auto& sk = groom.skin_vertices[vi];
                        for (std::size_t j = 0; j < 4; ++j)
                            if (sk.joints[j] >= nane::character_total_bone_count) w += sk.weights[j];
                        return w * nane::character_hair_max_travel;
                    };
                    for (const float t : {0.25F, 0.5F, 0.75F, 1.F}) {
                        const auto q = glm::mix(glm::vec3(start[0], start[1], start[2]),
                            glm::vec3(end[0], end[1], end[2]), t);
                        const float inward = glm::mix(travel(edge - 2), travel(edge), t);
                        NANE_EXPECT(glm::length((q - sphere_center) / sphere_radii) - inward / 0.10F > 0.990F,
                            "The full moving ribbon must clear the crown between sample points");
                    }
                }
            }
        }
    }
    return true;
}

bool test_optional_hair_motion() {
    auto pkg = nane::make_default_character_package("moving_hair", "Moving hair");
    pkg.wardrobe.hair_style = nane::HairStyle::ponytail;
    pkg.wardrobe.groom.density = 0.15F;
    NANE_EXPECT(nane::build_character_skeleton(pkg).bones.size() == nane::character_total_bone_count,
        "Legacy packages keep their original rig");
    pkg.wardrobe.groom.physics = true;
    const auto mesh = nane::build_character_mesh(pkg);
    const auto& rig = mesh.skeleton;
    NANE_EXPECT(rig.bones.size() == nane::character_total_bone_count + 3, "Physics adds three spring anchors");
    bool free_tip = false;
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& sk = mesh.skin_vertices[i];
        for (std::size_t j = 0; j < 4; ++j) {
            if (sk.joints[j] < nane::character_total_bone_count || sk.weights[j] <= 0.F) continue;
            const auto& uv = mesh.vertices[i].texcoord;
            NANE_EXPECT(uv[0] >= 1.F && uv[0] < 361.F && uv[1] < 0.97F,
                "Only emerged scalp fibers can follow a spring");
            free_tip |= sk.weights[j] > 0.3F;
        }
    }
    NANE_EXPECT(free_tip, "Loose ponytail fibers must retain a visible range of travel");
    nane::CharacterHairMotion motion{};
    nane::SkeletonPose pose{};
    nane::set_bind_pose(rig, pose);
    nane::recompute_skeleton_pose_matrices(rig, pose);
    motion.update(rig, pose, 1.F / 60.F);
    pose.local[6].translation.x += 0.04F;
    nane::recompute_skeleton_pose_matrices(rig, pose);
    motion.update(rig, pose, 1.F / 60.F);
    const auto rest = rig.bones.back().local_bind_translation;
    const auto lag = pose.local[pose.bone_count - 1].translation - rest;
    NANE_EXPECT(lag.x < -0.001F && glm::length(lag) <= nane::character_hair_max_travel + 1.e-5F,
        "Hair must lag a moving head within its contact budget");
    for (int i = 0; i < 120; ++i) motion.update(rig, pose, 1.F / 60.F);
    NANE_EXPECT(glm::length(pose.local[pose.bone_count - 1].translation - rest) < 1.e-5F,
        "Hair must settle when head movement stops");
    const auto clips = nane::generate_character_animation_clips(pkg, rig);
    bool baked_motion = false;
    for (const auto& clip : clips) {
        const auto& track = clip.tracks.back();
        NANE_EXPECT(track.bone_name == rig.bones.back().name && track.translations.size() > 2,
            "Cooked clips must contain spring motion");
        for (const auto& key : track.translations) {
            const float travel = glm::length(key.value - rest);
            NANE_EXPECT(std::isfinite(travel) && travel <= nane::character_hair_max_travel + 1.e-5F,
                "Every cooked sample must be finite and stay inside the travel bound");
            baked_motion |= travel > 0.001F;
        }
        if (clip.looping) NANE_EXPECT(track.translations.front().value == track.translations.back().value,
            "The baked spring must loop continuously");
    }
    NANE_EXPECT(baked_motion, "Cooked spring tracks must move");
    return true;
}

bool test_production_skin_eyes_and_strand_groom() {
    nane::CharacterPackage pkg = nane::make_default_character_package("prod_check", "Prod");
    NANE_EXPECT(pkg.wardrobe.top_style == nane::TopGarmentStyle::none,
               "Default character must defer top clothing");
    NANE_EXPECT(pkg.wardrobe.bottom_style == nane::BottomGarmentStyle::none,
               "Default character must defer bottom clothing");
    NANE_EXPECT(pkg.wardrobe.footwear_style == nane::FootwearStyle::barefoot,
               "Default character must default to barefoot");
    NANE_EXPECT(!pkg.wardrobe.has_belt, "Default character must have no belt");
    NANE_EXPECT(pkg.wardrobe.studio_underwear, "Default character must enable studio_underwear");

    pkg.wardrobe.has_beard = false;
    const auto mesh_no_beard = nane::build_character_mesh(pkg);
    NANE_EXPECT(mesh_no_beard.indices.size() / 3U >= 80000U,
               "Curved body subdivision must produce >= 80k triangles");
    for (const auto& sv : mesh_no_beard.skin_vertices) {
        float sum = 0.0F;
        for (std::size_t k = 0U; k < 4U; ++k) {
            NANE_EXPECT(sv.joints[k] < nane::character_total_bone_count,
                       "All skin joint indices including hair must be < 50");
            sum += sv.weights[k];
        }
        NANE_EXPECT(sum >= 0.99F && sum <= 1.01F,
                   "All skin weights including strand hair must be normalized");
    }

    auto find_sub = [](const nane::CharacterMeshBuildResult& m, std::string_view name)
        -> const nane::CharacterSubmeshBuild* {
        for (const auto& sub : m.submeshes) {
            if (sub.name == name) {
                return &sub;
            }
        }
        return nullptr;
    };

    const auto* skin_sub = find_sub(mesh_no_beard, "skin");
    const auto* eyes_sub = find_sub(mesh_no_beard, "eyes");
    const auto* cornea_sub = find_sub(mesh_no_beard, "cornea");
    const auto* hair_sub = find_sub(mesh_no_beard, "hair");
    NANE_EXPECT(skin_sub != nullptr, "Missing skin submesh");
    NANE_EXPECT(eyes_sub != nullptr, "Missing eyes submesh");
    NANE_EXPECT(cornea_sub != nullptr, "Missing cornea submesh");
    NANE_EXPECT(hair_sub != nullptr, "Missing hair submesh");

    NANE_EXPECT(skin_sub->material.subsurface_profile == nane::SubsurfaceProfile::skin,
               "Skin submesh must use SubsurfaceProfile::skin");
    NANE_EXPECT(std::abs(skin_sub->material.ior - 1.38F) < 0.02F,
               "Skin IOR must be ~1.38");
    NANE_EXPECT(cornea_sub->material.roughness <= 0.05F && cornea_sub->material.ior >= 1.37F,
               "Cornea must use glossy wet ocular properties");
    NANE_EXPECT(hair_sub->material.model == nane::MaterialModel::strand_hair,
               "Hair submesh must use MaterialModel::strand_hair");

    for (std::uint32_t i = 0U; i < hair_sub->index_count; ++i) {
        const std::uint32_t idx = mesh_no_beard.indices[hair_sub->first_index + i];
        NANE_EXPECT(idx < mesh_no_beard.vertices.size(), "Hair index out of bounds");
        const auto& t = mesh_no_beard.vertices[idx].tangent;
        const float len = std::hypot(t[0], t[1], t[2]);
        NANE_EXPECT(std::abs(len - 1.0F) < 0.02F,
                   "Hair vertex tangent must be unit fiber direction");
    }

    nane::CharacterPackage pkg_beard = pkg;
    pkg_beard.wardrobe.has_beard = true;
    const auto mesh_beard = nane::build_character_mesh(pkg_beard);
    const auto* hair_beard_sub = find_sub(mesh_beard, "hair");
    NANE_EXPECT(hair_beard_sub != nullptr, "Missing beard hair submesh");
    NANE_EXPECT(hair_beard_sub->index_count > hair_sub->index_count,
               "Enabling 3D beard must increase hair submesh index count");

    ScopedTempDir tmp("nane_char_prod_cook");
    nane::CharacterCookOptions opts{};
    opts.texture_resolution = 128U;
    nane::CharacterCookReport report{};
    std::string err;
    pkg_beard.body.detail_tier = nane::CharacterDetailTier::high;
    NANE_EXPECT(nane::cook_character_package_to_project(pkg_beard, tmp.dir, opts, report, err), err);
    const auto reloaded = nane::load_cooked_model_asset(tmp.dir / "assets", report.model_asset_relative);
    NANE_EXPECT(static_cast<bool>(reloaded), reloaded.error().message);

    auto find_cooked_mat = [&](std::string_view name) -> const nane::CookedModelMaterial* {
        for (const auto& mat : reloaded.value().materials) {
            if (mat.name == name) {
                return &mat;
            }
        }
        return nullptr;
    };
    const auto* c_skin = find_cooked_mat("skin");
    const auto* c_cornea = find_cooked_mat("cornea");
    const auto* c_hair = find_cooked_mat("hairstyle");
    NANE_EXPECT(c_skin != nullptr && c_cornea != nullptr && c_hair != nullptr,
               "Cooked model must contain skin, cornea, and hair materials");
    NANE_EXPECT(c_skin->factors.subsurface_profile == nane::SubsurfaceProfile::skin,
               "Cooked skin material must retain SubsurfaceProfile::skin");
    NANE_EXPECT((c_skin->coverage & nane::material_coverage_packed_ao_bit) != 0U,
               "Cooked skin material must enable packed AO in metallic_roughness.r");
    NANE_EXPECT((c_cornea->coverage & nane::material_coverage_glass_bit) != 0U,
               "Cooked cornea material must enable glass flag");
    NANE_EXPECT((c_cornea->coverage & nane::material_coverage_two_sided_bit) == 0U,
               "Cooked cornea material must keep single-sided dome rendering");
    NANE_EXPECT(c_hair->factors.model == nane::MaterialModel::strand_hair,
               "Cooked hair material must retain MaterialModel::strand_hair");
    NANE_EXPECT((c_hair->coverage & nane::material_coverage_two_sided_bit) != 0U,
               "Cooked hair material must be double-sided");
    NANE_EXPECT((c_hair->coverage & nane::material_coverage_packed_ao_bit) != 0U,
               "Cooked hair material must enable packed AO in metallic_roughness.r");
    NANE_EXPECT((c_hair->coverage & nane::material_coverage_alpha_mask_bit) != 0U,
               "Cooked locks require filtered alpha-mask coverage");
    const auto texture_file = tmp.dir / "assets" / report.model_asset_relative.parent_path() /
        "textures/hairstyle_base_color.nanetexture.json";
    std::ifstream texture_input(texture_file);
    const auto texture = Json::parse(texture_input, nullptr, false);
    NANE_EXPECT(texture.is_object() && texture.value("width", 0U) == opts.texture_resolution &&
               texture.value("height", 0U) == opts.texture_resolution,
               "Fitted locks must respect a smaller explicit texture budget");
    const auto& game_mesh = reloaded.value();
    NANE_EXPECT(game_mesh.prebaked_lods && game_mesh.skinned_lods && !game_mesh.generate_lods,
               "A new character must ship with prepared skinned LODs");
    NANE_EXPECT(report.triangle_count <= 150000 && game_mesh.skin_vertices.size() == game_mesh.vertices.size(),
               "A dressed game mesh must fit the portrait budget and retain matching skin weights");
    const auto locks = std::ranges::find(game_mesh.submeshes, std::string("hairstyle"), &nane::CookedModelSubmesh::name);
    NANE_EXPECT(locks != game_mesh.submeshes.end() && locks->index_count < hair_beard_sub->index_count / 2,
               "Publishing must replace authored strand geometry with textured locks");
    NANE_EXPECT(locks->lod_count.back() < locks->lod_count[1] && locks->lod_count[1] < locks->lod_count.front(),
               "Hair must have its own progressively cheaper geometry");
    const auto detail = std::ranges::find(game_mesh.submeshes, std::string("hair_detail"), &nane::CookedModelSubmesh::name);
    NANE_EXPECT(detail != game_mesh.submeshes.end() && detail->material_index == locks->material_index &&
               detail->lod_count[0] > 0 && detail->lod_count[0] < locks->lod_count[0],
               "Portrait fibers must share the lock atlas and fit inside the primary lock budget");
    for (unsigned level = 1; level < nane::model_lod_count; ++level) {
        NANE_EXPECT(detail->lod_count[level] == 0 && detail->lod_error[level] > 0.F &&
                   std::isfinite(detail->lod_error[level]) && locks->lod_count[level] > 0,
                   "Subpixel detail must disappear while the hairstyle remains visible");
    }
    for (const auto index : std::span(game_mesh.indices).subspan(locks->first_index, locks->index_count)) {
        const auto uv = game_mesh.vertices[index].texcoord;
        NANE_EXPECT(uv[0] > 0.F && uv[0] < 1.F && uv[1] > 0.F && uv[1] < 1.F,
                   "Published hair must sample the two-dimensional fiber atlas");
    }

    const std::filesystem::path repo_root =
        std::filesystem::path(__FILE__).parent_path().parent_path();
    for (const char* rel : {"characters/lyra_vance.nanechar.json", "characters/warden_kane.nanechar.json"}) {
        const auto p = repo_root / rel;
        nane::CharacterPackage showcase{};
        NANE_EXPECT(nane::load_character_package_file(p, showcase, err), err);
    }

    return true;
}

[[nodiscard]] bool read_file_bytes(
    const std::filesystem::path& path,
    std::string& out_bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out_bytes.assign(
        std::istreambuf_iterator<char>(in),
        std::istreambuf_iterator<char>{});
    return true;
}

#ifdef _WIN32
struct ScopedWinHandle final {
    HANDLE handle{INVALID_HANDLE_VALUE};
    explicit ScopedWinHandle(const HANDLE h = INVALID_HANDLE_VALUE) noexcept
        : handle(h) {}
    ~ScopedWinHandle() { close(); }
    void close() noexcept {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }
    ScopedWinHandle(const ScopedWinHandle&) = delete;
    ScopedWinHandle& operator=(const ScopedWinHandle&) = delete;
};

[[nodiscard]] std::wstring quote_win32_arg(const std::wstring_view arg) {
    std::wstring out = L"\"";
    for (const wchar_t ch : arg) {
        if (ch == L'"') {
            out += L"\\\"";
        } else {
            out.push_back(ch);
        }
    }
    out.push_back(L'"');
    return out;
}

[[nodiscard]] bool run_studio_cli_capture(
    const std::filesystem::path& exe_path,
    const std::vector<std::wstring>& args,
    const std::filesystem::path& stdout_log,
    int& out_exit_code,
    std::string& out_stdout) {
    std::wstring cmdline = quote_win32_arg(exe_path.wstring());
    for (const auto& a : args) {
        cmdline.push_back(L' ');
        cmdline += quote_win32_arg(a);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    ScopedWinHandle h_stdout;
    h_stdout.handle = CreateFileW(
        stdout_log.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        &sa,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h_stdout.handle == INVALID_HANDLE_VALUE) {
        return false;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = h_stdout.handle;
    si.hStdError = h_stdout.handle;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            exe_path.c_str(),
            cmdline.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        return false;
    }
    ScopedWinHandle h_proc{pi.hProcess};
    ScopedWinHandle h_thread{pi.hThread};
    WaitForSingleObject(h_proc.handle, 120'000U);
    DWORD exit_dw = 1U;
    GetExitCodeProcess(h_proc.handle, &exit_dw);
    out_exit_code = static_cast<int>(exit_dw);

    h_stdout.close();
    return read_file_bytes(stdout_log, out_stdout);
}
#endif

bool test_unified_character_studio_cli_discover_and_verify() {
    ScopedTempDir tmp("nane_char_studio_cli");
    const auto chars_dir = tmp.dir / "characters";
    std::filesystem::create_directories(chars_dir);

    std::string err;
    {
        auto p_z = nane::make_default_character_package("zeta_scout", "Zeta Scout");
        auto p_a = nane::make_default_character_package("alpha_guard", "Alpha Guard");
        if (!nane::save_character_package_file(
                nane::default_character_package_path(tmp.dir, "zeta_scout"), p_z, err) ||
            !nane::save_character_package_file(
                nane::default_character_package_path(tmp.dir, "alpha_guard"), p_a, err)) {
            std::cerr << "Failed to write discovery fixtures: " << err << "\n";
            return false;
        }
        std::ofstream non_pkg(chars_dir / "notes.json");
        non_pkg << "{\"note\": true}\n";
    }

    const auto discovered = nane::discover_project_character_packages(tmp.dir);
    if (discovered.size() != 2U ||
        discovered[0].filename().string() != "alpha_guard.nanechar.json" ||
        discovered[1].filename().string() != "zeta_scout.nanechar.json") {
        std::cerr << "discover_project_character_packages ordering mismatch (count="
                  << discovered.size() << ")\n";
        return false;
    }

#ifdef _WIN32
    const auto studio_exe = nane::find_sibling_executable("nane_character_studio.exe");
    if (!studio_exe) {
        std::cerr << "Could not find sibling nane_character_studio.exe\n";
        return false;
    }

    const std::filesystem::path cli_log = tmp.dir / "cli_cook_stdout.json";
    int exit_code = -1;
    std::string stdout_text;
    const std::vector<std::wstring> cook_args{
        L"--cli",
        L"--project", tmp.dir.wstring(),
        L"--character", L"hero_test",
        L"--name", L"Hero Test",
        L"--full-prompt", L"brave female scout crimson cloak",
        L"--tex-res", L"256",
        L"--cook",
        L"--verify",
        L"--json",
        L"--offline",
    };
    if (!run_studio_cli_capture(*studio_exe, cook_args, cli_log, exit_code, stdout_text) ||
        exit_code != 0) {
        std::cerr << "Unified studio CLI cook/verify failed (exit=" << exit_code
                  << "): " << stdout_text << "\n";
        return false;
    }

    const Json cook_json = Json::parse(stdout_text, nullptr, false);
    if (cook_json.is_discarded() ||
        cook_json.value("status", "") != "ok" ||
        !cook_json.value("verified", false) ||
        !cook_json.value("cooked", false) ||
        !cook_json.value("saved", false) ||
        cook_json.value("slug", "") != "hero_test" ||
        cook_json.value("bones", 0U) != 50U ||
        cook_json.value("vertices", 0U) < 5000U ||
        cook_json.value("audio_clips", 0U) < 1U ||
        cook_json.value("animation_clips", 0U) < 1U) {
        std::cerr << "Unexpected CLI JSON output: " << stdout_text << "\n";
        return false;
    }

    // Re-load saved package & re-verify via verify_cooked_character_outputs,
    // plus confirm detection when a cooked artifact is deleted.
    nane::CharacterPackage reloaded{};
    if (!nane::load_character_package_file(
            nane::default_character_package_path(tmp.dir, "hero_test"), reloaded, err)) {
        std::cerr << "Failed to reload saved hero_test package: " << err << "\n";
        return false;
    }
    nane::CharacterCookOptions opts{};
    opts.texture_resolution = 256U;
    opts.overwrite_existing = true;
    nane::CharacterCookReport report{};
    if (!nane::cook_character_package_to_project(reloaded, tmp.dir, opts, report, err) ||
        !nane::verify_cooked_character_outputs(tmp.dir, report, err)) {
        std::cerr << "verify_cooked_character_outputs failed: " << err << "\n";
        return false;
    }
    const std::filesystem::path cooked_model =
        tmp.dir / "assets" / report.model_asset_relative;
    std::filesystem::remove(cooked_model);
    if (nane::verify_cooked_character_outputs(tmp.dir, report, err)) {
        std::cerr << "Expected verify_cooked_character_outputs to fail on missing model\n";
        return false;
    }

    // Dry-run against saved package must not modify it.
    const std::filesystem::path dry_log = tmp.dir / "cli_dry_stdout.json";
    const auto pkg_file = nane::default_character_package_path(tmp.dir, "hero_test");
    std::string pkg_before;
    if (!read_file_bytes(pkg_file, pkg_before)) {
        std::cerr << "Failed reading package before dry-run.\n";
        return false;
    }

    const std::vector<std::wstring> dry_args{
        L"--cli",
        L"--character", pkg_file.wstring(),
        L"--dry-run",
        L"--json",
        L"--offline",
    };
    if (!run_studio_cli_capture(*studio_exe, dry_args, dry_log, exit_code, stdout_text) ||
        exit_code != 0) {
        std::cerr << "Dry-run CLI failed (exit=" << exit_code << "): " << stdout_text << "\n";
        return false;
    }
    const Json dry_json = Json::parse(stdout_text, nullptr, false);
    if (dry_json.is_discarded() ||
        dry_json.value("status", "") != "ok" ||
        !dry_json.value("dry_run", false) ||
        dry_json.value("slug", "") != "hero_test" ||
        dry_json.value("bones", 0U) != 50U) {
        std::cerr << "Unexpected dry-run JSON: " << stdout_text << "\n";
        return false;
    }
    std::string pkg_after;
    if (!read_file_bytes(pkg_file, pkg_after) || pkg_before != pkg_after) {
        std::cerr << "--dry-run modified character package on disk\n";
        return false;
    }

    // Exercise the samples distributed with an independently built studio.
    {
        const auto lyra_path = studio_exe->parent_path() / "character_studio/examples/characters/lyra_vance.nanechar.json";
        std::string lyra_before;
        if (!read_file_bytes(lyra_path, lyra_before)) {
            std::cerr << "Failed reading showcase lyra_vance before dry-run.\n";
            return false;
        }

        const std::filesystem::path lyra_log = tmp.dir / "cli_lyra_dry.json";
        const std::vector<std::wstring> lyra_args{
            L"--cli",
            L"--character", lyra_path.wstring(),
            L"--dry-run",
            L"--json",
            L"--offline",
        };
        if (!run_studio_cli_capture(*studio_exe, lyra_args, lyra_log, exit_code, stdout_text) ||
            exit_code != 0) {
            std::cerr << "Showcase lyra_vance dry-run failed: " << stdout_text << "\n";
            return false;
        }
        const Json lyra_json = Json::parse(stdout_text, nullptr, false);
        if (lyra_json.is_discarded() ||
            !lyra_json.value("dry_run", false) ||
            lyra_json.value("slug", "") != "lyra_vance") {
            std::cerr << "Unexpected showcase dry-run JSON: " << stdout_text << "\n";
            return false;
        }
        std::string lyra_after;
        if (!read_file_bytes(lyra_path, lyra_after) || lyra_before != lyra_after) {
            std::cerr << "Showcase lyra_vance.nanechar.json was modified by dry-run!\n";
            return false;
        }
    }
#endif
    return true;
}

bool test_base_library_and_detail_tiers() {
    using namespace nane;
    ScopedTempDir tmp("nane_char_tier");
    const auto legacy = tmp.dir / "legacy.nanechar.json";
    std::string error;
    CharacterPackage pkg = make_default_character_package("legacy", "Legacy");
    NANE_EXPECT(save_character_package_file(legacy, pkg, error), error);
    Json json;
    { std::ifstream input(legacy); input >> json; }
    json.at("body").erase("base_model");
    json.at("body").erase("detail_tier");
    { std::ofstream output(legacy); output << json; }
    NANE_EXPECT(load_character_package_file(legacy, pkg, error), error);
    NANE_EXPECT(pkg.body.base_model == CharacterBaseModel::classic &&
        pkg.body.detail_tier == CharacterDetailTier::medium, "Legacy recipes must default to Classic Medium");
    pkg.wardrobe.hair_style = HairStyle::bald;
    for (auto gender : {CharacterGender::male, CharacterGender::female}) {
        pkg.body.gender = gender;
        pkg.body.detail_tier = CharacterDetailTier::low;
        std::vector<std::vector<glm::vec3>> faces;
        for (const auto name : character_base_names) {
            pkg.body.base_model = *parse_character_base_model(name);
            const auto mesh = build_character_mesh(pkg);
            std::vector<glm::vec3> face;
            for (const auto& patch : mesh.head_skin_patches) {
                const auto& pos = mesh.vertices[patch.mesh_corners[0]].position;
                face.emplace_back(pos[0], pos[1], pos[2]);
            }
            NANE_EXPECT(!face.empty(), "Missing sculptable face");
            for (const auto& other : faces) {
                NANE_EXPECT(face.size() == other.size(), "Bases must share head control topology");
                float peak = 0.F;
                for (std::size_t i = 0; i < face.size(); ++i) peak = std::max(peak, glm::distance(face[i], other[i]));
                NANE_EXPECT(peak > .006F, "Distinct bases must change the actual face geometry");
            }
            faces.push_back(std::move(face));
        }
        std::vector<BakedPbrTextureSet> skins;
        std::size_t last_count = 0;
        for (auto tier : {CharacterDetailTier::low, CharacterDetailTier::medium, CharacterDetailTier::high}) {
            pkg.body.detail_tier = tier;
            const auto mesh = build_character_mesh(pkg);
            NANE_EXPECT(mesh.indices.size() > last_count, "Each detail tier must increase geometric resolution");
            last_count = mesh.indices.size();
            if (gender == CharacterGender::female) {
                CharacterMeshBuildResult skin_only;
                skin_only.submeshes.push_back(mesh.submeshes.front());
                auto textures = bake_character_textures(pkg, skin_only, 128);
                NANE_EXPECT(textures.size() == 1 && textures.front().slot_name == "skin", "Missing skin maps");
                for (const auto& previous : skins) {
                    const auto& current = textures.front();
                    NANE_EXPECT(current.base_color_rgba != previous.base_color_rgba &&
                        current.normal_rgba != previous.normal_rgba &&
                        current.metallic_roughness_rgba != previous.metallic_roughness_rgba,
                        "Each tier needs its own pigment, normal and surface response even at equal resolution");
                }
                skins.push_back(std::move(textures.front()));
            }
            if (tier != CharacterDetailTier::high) continue;
            NANE_EXPECT(mesh.skeleton.bones.size() == character_high_bone_count, "Missing High facial rig");
            std::array<float, 4> influence{};
            for (const auto& v : mesh.skin_vertices) {
                float sum = 0.F;
                for (std::size_t k = 0; k < 4; ++k) {
                    NANE_EXPECT(v.joints[k] < mesh.skeleton.bones.size() && v.weights[k] >= 0.F, "Invalid High influence");
                    sum += v.weights[k];
                    if (v.joints[k] >= character_total_bone_count) {
                        influence[v.joints[k] - character_total_bone_count] += v.weights[k];
                    }
                }
                NANE_EXPECT(std::abs(sum - 1.F) < .001F, "High weights must be normalized");
            }
            for (float value : influence) NANE_EXPECT(value > 1.F, "Every additional facial bone must deform the head");
            const auto mouth = std::ranges::find(mesh.submeshes, "inner_mouth", &CharacterSubmeshBuild::name);
            NANE_EXPECT(mouth != mesh.submeshes.end(), "High needs visible dentition for speech and expressions");
            const auto eyes = std::ranges::find(mesh.submeshes, "eyes", &CharacterSubmeshBuild::name);
            NANE_EXPECT(eyes != mesh.submeshes.end() && eyes->index_count > 3000,
                "High needs independently fitted optical surfaces on both eyes");
            bool upper = false, lower = false;
            for (std::size_t i = mouth->first_index; i < mouth->first_index + mouth->index_count; ++i) {
                const auto joint = mesh.skin_vertices[mesh.indices[i]].joints[0];
                upper |= joint == 6;
                lower |= joint == 38;
            }
            NANE_EXPECT(upper && lower, "Upper and lower dental arches must follow separate bones");
            FacialPreviewParams face{};
            face.eye_blink = face.smile = face.jaw_open = 1.F;
            SkeletonPose pose{};
            set_bind_pose(mesh.skeleton, pose);
            apply_facial_preview_pose(mesh.skeleton, face, pose);
            NANE_EXPECT(std::abs(pose.local[50].rotation.x) > .05F &&
                pose.local[52].translation.y > mesh.skeleton.bones[52].local_bind_translation.y + .002F &&
                std::abs(pose.local[38].rotation.x) > .17F, "Blink, smile and jaw controls must drive the portrait rig");
        }
    }
    return true;
}

bool test_anatomical_rig_and_human_locomotion_biomechanics() {
    constexpr std::size_t bone_pelvis = 1U;
    constexpr std::size_t bone_spine_03 = 4U;
    constexpr std::size_t bone_upper_arm_l = 8U;
    constexpr std::size_t bone_forearm_l = 9U;
    constexpr std::size_t bone_hand_l = 10U;
    constexpr std::size_t bone_index_l = 12U;
    constexpr std::size_t bone_middle_l = 13U;
    constexpr std::size_t bone_pinky_l = 14U;
    constexpr std::size_t bone_upper_arm_r = 16U;
    constexpr std::size_t bone_forearm_r = 17U;
    constexpr std::size_t bone_hand_r = 18U;
    constexpr std::size_t bone_index_r = 20U;
    constexpr std::size_t bone_middle_r = 21U;
    constexpr std::size_t bone_pinky_r = 22U;
    constexpr std::size_t bone_thigh_l = 23U;
    constexpr std::size_t bone_shin_l = 24U;
    constexpr std::size_t bone_foot_l = 25U;
    constexpr std::size_t bone_toe_l = 26U;
    constexpr std::size_t bone_foot_r = 29U;
    constexpr std::size_t bone_toe_r = 30U;
    constexpr std::size_t bone_shoulder_twist_l = 31U;
    constexpr std::size_t bone_forearm_twist_l = 32U;
    constexpr std::size_t bone_shoulder_twist_r = 33U;
    constexpr std::size_t bone_forearm_twist_r = 34U;
    constexpr std::size_t bone_jaw = 38U;
    constexpr std::size_t bone_lip_upper = 39U;
    constexpr std::size_t bone_lip_lower = 40U;

    const auto bind_model_pos =
        [](const nane::CookedSkeletonAsset& skel, const std::size_t idx) -> glm::vec3 {
            return glm::vec3(glm::inverse(skel.bones[idx].inverse_bind_matrix)[3]);
        };

    const auto quat_angle_deg = [](const glm::quat& q_in) -> float {
        const float len = glm::length(q_in);
        if (len <= 1.0e-6F) {
            return 0.0F;
        }
        const glm::quat q = q_in / len;
        return glm::degrees(2.0F * std::acos(std::clamp(std::abs(q.w), 0.0F, 1.0F)));
    };

    const auto extract_mat_yaw = [](const glm::mat4& m) -> float {
        const glm::vec3 fwd = glm::vec3(m[2]);
        return std::atan2(fwd.x, fwd.z);
    };

    const auto find_clip_index =
        [](const std::vector<nane::AnimationClip>& clips,
           const std::string_view name) -> std::optional<std::size_t> {
            for (std::size_t i = 0U; i < clips.size(); ++i) {
                if (clips[i].name == name) {
                    return i;
                }
            }
            return std::nullopt;
        };

    struct TwistMidpointSpec {
        std::size_t twist_idx;
        std::size_t a_idx;
        std::size_t b_idx;
        const char* name;
    };
    constexpr std::array<TwistMidpointSpec, 4U> twist_specs{{
        {bone_shoulder_twist_l, bone_upper_arm_l, bone_forearm_l, "ShoulderTwist_L"},
        {bone_forearm_twist_l, bone_forearm_l, bone_hand_l, "ForearmTwist_L"},
        {bone_shoulder_twist_r, bone_upper_arm_r, bone_forearm_r, "ShoulderTwist_R"},
        {bone_forearm_twist_r, bone_forearm_r, bone_hand_r, "ForearmTwist_R"},
    }};

    constexpr std::array<std::size_t, 6U> finger_bones{
        bone_index_l, bone_middle_l, bone_pinky_l,
        bone_index_r, bone_middle_r, bone_pinky_r,
    };

    constexpr std::array<std::string_view, 8U> looping_clip_names{
        "idle", "walk", "run", "turn_left", "turn_right", "fall", "wave", "talk",
    };

    for (const nane::CharacterGender gender :
         {nane::CharacterGender::female, nane::CharacterGender::male}) {
        const std::string label =
            (gender == nane::CharacterGender::female) ? "female" : "male";
        nane::CharacterPackage pkg = nane::make_default_character_package(
            "rig_bio_" + label, "Rig Bio " + label);
        pkg.body.gender = gender;

        const auto mesh = nane::build_character_mesh(pkg);
        const auto clips = nane::generate_character_animation_clips(pkg, mesh.skeleton);
        NANE_EXPECT(mesh.skeleton.bones.size() == nane::character_total_bone_count,
                   label + ": Expected 50-bone character skeleton");
        NANE_EXPECT(mesh.vertices.size() == mesh.skin_vertices.size(),
                   label + ": Skin vertex count must match vertex count");

        NANE_EXPECT(mesh.skeleton.bones[bone_jaw].name == "Jaw" &&
                   mesh.skeleton.bones[bone_lip_upper].name == "Lip_Upper" &&
                   mesh.skeleton.bones[bone_lip_lower].name == "Lip_Lower",
                   label + ": Facial bone indices 38/39/40 mismatch");

        // 1. TMJ Jaw placement, Lip_Upper/Lip_Lower vertical ordering, collinear twists,
        //    and swapped lip skin-weight regression check.
        const glm::vec3 jaw_bind = bind_model_pos(mesh.skeleton, bone_jaw);
        const glm::vec3 lip_upper_bind = bind_model_pos(mesh.skeleton, bone_lip_upper);
        const glm::vec3 lip_lower_bind = bind_model_pos(mesh.skeleton, bone_lip_lower);
        NANE_EXPECT(lip_upper_bind.z - jaw_bind.z > 0.05F,
                   label + ": Jaw (38) bind Z must be posterior to Lip_Upper (39) by > 0.05 m");
        NANE_EXPECT(lip_lower_bind.z - jaw_bind.z > 0.05F,
                   label + ": Jaw (38) bind Z must be posterior to Lip_Lower (40) by > 0.05 m");
        NANE_EXPECT(lip_upper_bind.y > lip_lower_bind.y,
                   label + ": Lip_Upper (39) bind Y must exceed Lip_Lower (40) bind Y");

        for (const TwistMidpointSpec& tc : twist_specs) {
            const glm::vec3 actual = bind_model_pos(mesh.skeleton, tc.twist_idx);
            const glm::vec3 expected = glm::mix(
                bind_model_pos(mesh.skeleton, tc.a_idx),
                bind_model_pos(mesh.skeleton, tc.b_idx),
                0.50F);
            NANE_EXPECT(glm::length(actual - expected) < 1.0e-4F,
                       label + ": Twist bone " + tc.name + " must lie at exact 50% midpoint");
        }

        std::optional<std::size_t> skin_sub_idx;
        for (std::size_t s = 0U; s < mesh.submeshes.size(); ++s) {
            if (mesh.submeshes[s].name == "skin") {
                skin_sub_idx = s;
                break;
            }
        }
        NANE_EXPECT(skin_sub_idx.has_value(), label + ": Missing skin submesh");
        const auto& skin_sub = mesh.submeshes[*skin_sub_idx];

        std::vector<std::uint8_t> visited(mesh.vertices.size(), 0U);
        std::vector<std::uint32_t> upper_lip_verts;
        std::vector<std::uint32_t> lower_lip_verts;
        const std::uint32_t skin_end = skin_sub.first_index + skin_sub.index_count;
        for (std::uint32_t ii = skin_sub.first_index;
             ii < skin_end && ii < mesh.indices.size();
             ++ii) {
            const std::uint32_t vi = mesh.indices[ii];
            if (vi >= mesh.vertices.size() || visited[vi] != 0U) {
                continue;
            }
            visited[vi] = 1U;
            const auto& sv = mesh.skin_vertices[vi];
            std::uint16_t dom_joint = 0U;
            float dom_weight = -1.0F;
            for (std::size_t k = 0U; k < 4U; ++k) {
                if (sv.weights[k] <= 0.0F) {
                    continue;
                }
                float joint_weight = 0.0F;
                for (std::size_t m = 0U; m < 4U; ++m) {
                    if (sv.joints[m] == sv.joints[k]) {
                        joint_weight += sv.weights[m];
                    }
                }
                if (joint_weight > dom_weight) {
                    dom_weight = joint_weight;
                    dom_joint = sv.joints[k];
                }
            }
            if (dom_joint == static_cast<std::uint16_t>(bone_lip_upper)) {
                upper_lip_verts.push_back(vi);
            } else if (dom_joint == static_cast<std::uint16_t>(bone_lip_lower)) {
                lower_lip_verts.push_back(vi);
            }
        }
        NANE_EXPECT(!upper_lip_verts.empty(),
                   label + ": Expected body vertices with dominant weight on Lip_Upper (39)");
        NANE_EXPECT(!lower_lip_verts.empty(),
                   label + ": Expected body vertices with dominant weight on Lip_Lower (40)");

        nane::FacialPreviewParams facial_closed{};
        nane::FacialPreviewParams facial_open{};
        facial_open.jaw_open = 1.0F;

        nane::SkeletonPose pose_closed{};
        nane::SkeletonPose pose_open{};
        nane::evaluate_character_preview_pose(
            mesh.skeleton, clips, "idle", 0.0F, facial_closed, pose_closed);
        nane::evaluate_character_preview_pose(
            mesh.skeleton, clips, "idle", 0.0F, facial_open, pose_open);

        const auto mean_lbs_dy =
            [&](const std::vector<std::uint32_t>& vert_indices) -> float {
                double sum_dy = 0.0;
                for (const std::uint32_t vi : vert_indices) {
                    const auto& p_arr = mesh.vertices[vi].position;
                    const auto& sv = mesh.skin_vertices[vi];
                    const glm::vec4 p(p_arr[0], p_arr[1], p_arr[2], 1.0F);
                    glm::vec4 skinned_closed(0.0F);
                    glm::vec4 skinned_open(0.0F);
                    for (std::size_t k = 0U; k < 4U; ++k) {
                        const float w = sv.weights[k];
                        if (w > 0.0F) {
                            const std::size_t j = sv.joints[k];
                            skinned_closed += w * (pose_closed.skin_matrices[j] * p);
                            skinned_open += w * (pose_open.skin_matrices[j] * p);
                        }
                    }
                    sum_dy += static_cast<double>(skinned_open.y - skinned_closed.y);
                }
                return static_cast<float>(sum_dy / static_cast<double>(vert_indices.size()));
            };

        const float mean_dy_bone39 = mean_lbs_dy(upper_lip_verts);
        const float mean_dy_bone40 = mean_lbs_dy(lower_lip_verts);
        NANE_EXPECT(mean_dy_bone40 < -0.008F,
                   label + ": Lip_Lower (40) vertices must drop on jaw_open (mean_dy=" +
                   std::to_string(mean_dy_bone40) + ")");
        NANE_EXPECT(std::abs(mean_dy_bone39) < 0.003F,
                   label + ": Lip_Upper (39) vertices must remain anchored on jaw_open (mean_dy=" +
                   std::to_string(mean_dy_bone39) + ")");

        // 2. Idle biomechanics: relaxed hanging arms, grounded feet, curled fingers.
        const glm::vec3 bind_hand_l = bind_model_pos(mesh.skeleton, bone_hand_l);
        const glm::vec3 bind_hand_r = bind_model_pos(mesh.skeleton, bone_hand_r);
        const glm::vec3 bind_foot_l = bind_model_pos(mesh.skeleton, bone_foot_l);
        const glm::vec3 bind_foot_r = bind_model_pos(mesh.skeleton, bone_foot_r);
        NANE_EXPECT(std::abs(bind_hand_l.x) > 0.44F && std::abs(bind_hand_r.x) > 0.44F,
                   label + ": Bind A-pose wrists must exceed 0.44 m width");

        const auto idle_idx = find_clip_index(clips, "idle");
        NANE_EXPECT(idle_idx.has_value(), label + ": Missing idle clip");
        const nane::AnimationClip& idle_clip = clips[*idle_idx];
        NANE_EXPECT(idle_clip.duration_seconds > 0.1F, label + ": Invalid idle clip duration");

        constexpr std::uint32_t idle_samples = 24U;
        nane::SkeletonPose pose{};
        for (std::uint32_t s = 0U; s < idle_samples; ++s) {
            const float t = (static_cast<float>(s) / static_cast<float>(idle_samples)) *
                idle_clip.duration_seconds;
            nane::sample_animation_clip(mesh.skeleton, idle_clip, t, idle_clip.looping, pose);
            nane::compute_model_space_pose(mesh.skeleton, pose);

            const glm::vec3 hand_l = glm::vec3(pose.model_space[bone_hand_l][3]);
            const glm::vec3 hand_r = glm::vec3(pose.model_space[bone_hand_r][3]);
            NANE_EXPECT(std::abs(hand_l.x) < 0.30F && std::abs(hand_r.x) < 0.30F,
                       label + ": idle wrists must hang naturally near torso (|x| < 0.30 m)");

            const glm::vec3 foot_l = glm::vec3(pose.model_space[bone_foot_l][3]);
            const glm::vec3 foot_r = glm::vec3(pose.model_space[bone_foot_r][3]);
            const glm::vec3 toe_l = glm::vec3(pose.model_space[bone_toe_l][3]);
            const glm::vec3 toe_r = glm::vec3(pose.model_space[bone_toe_r][3]);
            NANE_EXPECT(std::abs(foot_l.y - bind_foot_l.y) < 0.025F &&
                       std::abs(foot_r.y - bind_foot_r.y) < 0.025F,
                       label + ": idle feet must remain grounded near bind ankle Y");
            NANE_EXPECT(toe_l.y > 0.004F && toe_r.y > 0.004F,
                       label + ": idle toes must remain above Y=0 ground plane");

            for (const std::size_t finger_idx : finger_bones) {
                const float deg = quat_angle_deg(pose.local[finger_idx].rotation);
                NANE_EXPECT(deg > 5.0F,
                           label + ": idle fingers must have natural curl (> 5 deg)");
            }
        }

        // 3. Walk gait biomechanics: knee flexion phase, pelvis bob, torso counter-rotation,
        //    and narrow gait track.
        const auto walk_idx = find_clip_index(clips, "walk");
        NANE_EXPECT(walk_idx.has_value(), label + ": Missing walk clip");
        const nane::AnimationClip& walk_clip = clips[*walk_idx];
        NANE_EXPECT(walk_clip.duration_seconds > 0.1F, label + ": Invalid walk clip duration");

        // Add the controller's forward travel to the in-place clip. The loaded
        // ankle should remain planted between heel strike and the heel rise.
        for (const auto name : {"walk", "run"}) {
            const auto idx = find_clip_index(clips, name);
            NANE_EXPECT(idx.has_value(), "Missing locomotion clip");
            const auto& clip = clips[*idx];
            const bool running = clip.name == "run";
            const float speed = running ? pkg.acting.run_speed_mps : pkg.acting.walk_speed_mps;
            for (const bool right : {false, true}) {
                float low = std::numeric_limits<float>::max();
                float high = std::numeric_limits<float>::lowest();
                for (int k = 0; k <= 16; ++k) {
                    const float phase = (right ? .5F : 0.F) + glm::mix(running ? .08F : .15F,
                        running ? .19F : .34F, static_cast<float>(k) / 16.F);
                    const float time = phase * clip.duration_seconds;
                    nane::sample_animation_clip(mesh.skeleton, clip, time, false, pose);
                    nane::compute_model_space_pose(mesh.skeleton, pose);
                    const float forward = time * speed + pose.model_space[right ? bone_foot_r : bone_foot_l][3].z;
                    low = std::min(low, forward);
                    high = std::max(high, forward);
                }
                NANE_EXPECT(high - low < .012F, label + ": " + name + " foot slides during stance");
            }
        }

        constexpr std::uint32_t walk_samples = 36U;
        float max_swing_knee_l_deg = 0.0F;
        float max_stance_knee_l_deg = 0.0F;
        std::uint32_t swing_count = 0U;
        std::uint32_t stance_count = 0U;
        float min_pelvis_y = std::numeric_limits<float>::max();
        float max_pelvis_y = std::numeric_limits<float>::lowest();
        float max_walk_abs_foot_l_x = 0.0F;
        float peak_pelvis_yaw = -std::numeric_limits<float>::max();
        float spine03_model_yaw_at_peak = 0.0F;
        float spine03_rel_yaw_at_peak = 0.0F;

        for (std::uint32_t s = 0U; s < walk_samples; ++s) {
            const float phase = static_cast<float>(s) / static_cast<float>(walk_samples);
            const float t = phase * walk_clip.duration_seconds;
            nane::sample_animation_clip(mesh.skeleton, walk_clip, t, walk_clip.looping, pose);
            nane::compute_model_space_pose(mesh.skeleton, pose);

            const glm::vec3 thigh_l = glm::vec3(pose.model_space[bone_thigh_l][3]);
            const glm::vec3 shin_l = glm::vec3(pose.model_space[bone_shin_l][3]);
            const glm::vec3 foot_l = glm::vec3(pose.model_space[bone_foot_l][3]);
            const glm::vec3 u = glm::normalize(shin_l - thigh_l);
            const glm::vec3 v = glm::normalize(foot_l - shin_l);
            const float knee_deg = glm::degrees(std::acos(std::clamp(glm::dot(u, v), -1.0F, 1.0F)));

            if (phase >= 0.65F && phase <= 0.85F) {
                max_swing_knee_l_deg = (std::max)(max_swing_knee_l_deg, knee_deg);
                ++swing_count;
            }
            if (phase >= 0.25F && phase <= 0.40F) {
                max_stance_knee_l_deg = (std::max)(max_stance_knee_l_deg, knee_deg);
                ++stance_count;
            }

            const float pelvis_y = pose.model_space[bone_pelvis][3].y;
            min_pelvis_y = (std::min)(min_pelvis_y, pelvis_y);
            max_pelvis_y = (std::max)(max_pelvis_y, pelvis_y);
            max_walk_abs_foot_l_x = (std::max)(max_walk_abs_foot_l_x, std::abs(foot_l.x));

            const float pelvis_yaw = extract_mat_yaw(pose.model_space[bone_pelvis]);
            if (pelvis_yaw > peak_pelvis_yaw) {
                peak_pelvis_yaw = pelvis_yaw;
                spine03_model_yaw_at_peak = extract_mat_yaw(pose.model_space[bone_spine_03]);
                const glm::mat3 pelvis_rot(pose.model_space[bone_pelvis]);
                const glm::mat3 spine_rot(pose.model_space[bone_spine_03]);
                const glm::mat3 rel_rot = glm::transpose(pelvis_rot) * spine_rot;
                const glm::vec3 rel_fwd = rel_rot[2];
                spine03_rel_yaw_at_peak = std::atan2(rel_fwd.x, rel_fwd.z);
            }
        }

        NANE_EXPECT(swing_count > 0U && stance_count > 0U,
                   label + ": walk sampling must cover stance and swing windows");
        NANE_EXPECT(max_swing_knee_l_deg - max_stance_knee_l_deg >= 25.0F,
                   label + ": walk swing knee flexion (" + std::to_string(max_swing_knee_l_deg) +
                   " deg) must exceed stance (" + std::to_string(max_stance_knee_l_deg) +
                   " deg) by >= 25 deg");
        NANE_EXPECT(max_pelvis_y - min_pelvis_y > 0.012F,
                   label + ": walk Pelvis vertical bob must exceed 0.012 m");
        NANE_EXPECT(peak_pelvis_yaw > glm::radians(1.5F),
                   label + ": walk Pelvis must rotate in transverse yaw");
        NANE_EXPECT(spine03_model_yaw_at_peak < peak_pelvis_yaw &&
                   spine03_rel_yaw_at_peak < -glm::radians(1.5F),
                   label + ": Spine_03 must counter-rotate against peak Pelvis yaw");
        NANE_EXPECT(std::abs(bind_foot_l.x) - max_walk_abs_foot_l_x > 0.03F,
                   label + ": walk ankle X-width must be narrower than bind straddle by > 0.03 m");

        // 4. Twist bones activation during wave & loop continuity across all 8 looping clips.
        const auto wave_idx = find_clip_index(clips, "wave");
        NANE_EXPECT(wave_idx.has_value(), label + ": Missing wave clip");
        const nane::AnimationClip& wave_clip = clips[*wave_idx];
        NANE_EXPECT(wave_clip.duration_seconds > 0.1F, label + ": Invalid wave clip duration");

        float max_shoulder_twist_r_deg = 0.0F;
        float max_forearm_twist_r_deg = 0.0F;
        constexpr std::uint32_t wave_samples = 36U;
        for (std::uint32_t s = 0U; s < wave_samples; ++s) {
            const float t = (static_cast<float>(s) / static_cast<float>(wave_samples)) *
                wave_clip.duration_seconds;
            nane::sample_animation_clip(mesh.skeleton, wave_clip, t, wave_clip.looping, pose);
            max_shoulder_twist_r_deg = (std::max)(
                max_shoulder_twist_r_deg, quat_angle_deg(pose.local[bone_shoulder_twist_r].rotation));
            max_forearm_twist_r_deg = (std::max)(
                max_forearm_twist_r_deg, quat_angle_deg(pose.local[bone_forearm_twist_r].rotation));
        }
        NANE_EXPECT(max_shoulder_twist_r_deg > 5.0F,
                   label + ": wave must rotate ShoulderTwist_R (33) > 5 deg");
        NANE_EXPECT(max_forearm_twist_r_deg > 5.0F,
                   label + ": wave must rotate ForearmTwist_R (34) > 5 deg");

        nane::SkeletonPose pose_start{};
        nane::SkeletonPose pose_end{};
        for (const std::string_view clip_name : looping_clip_names) {
            const auto clip_idx = find_clip_index(clips, clip_name);
            NANE_EXPECT(clip_idx.has_value(),
                       label + ": Missing looping clip " + std::string(clip_name));
            const nane::AnimationClip& clip = clips[*clip_idx];
            NANE_EXPECT(clip.looping,
                       label + ": Expected clip " + std::string(clip_name) + " to be looping");
            NANE_EXPECT(clip.duration_seconds > 0.05F,
                       label + ": Expected valid duration for " + std::string(clip_name));

            // Evaluate with looping=false so duration_seconds samples the final authored keyframe
            // rather than wrapping back to 0.0F via fmod.
            nane::sample_animation_clip(mesh.skeleton, clip, 0.0F, false, pose_start);
            nane::compute_model_space_pose(mesh.skeleton, pose_start);
            nane::sample_animation_clip(
                mesh.skeleton, clip, clip.duration_seconds, false, pose_end);
            nane::compute_model_space_pose(mesh.skeleton, pose_end);
            NANE_EXPECT(pose_start.bone_count == nane::character_total_bone_count &&
                       pose_end.bone_count == nane::character_total_bone_count,
                       label + ": Pose bone count mismatch in loop check");

            float max_joint_pos_diff = 0.0F;
            for (std::size_t b = 0U; b < nane::character_total_bone_count; ++b) {
                const glm::vec3 p0 = glm::vec3(pose_start.model_space[b][3]);
                const glm::vec3 p1 = glm::vec3(pose_end.model_space[b][3]);
                max_joint_pos_diff = (std::max)(max_joint_pos_diff, glm::length(p1 - p0));
            }
            NANE_EXPECT(max_joint_pos_diff < 1.0e-3F,
                       label + ": Loop discontinuity in '" + std::string(clip_name) +
                       "' (max diff = " + std::to_string(max_joint_pos_diff) + " m)");
        }
    }

    return true;
}

[[nodiscard]] const nane::CharacterSubmeshBuild* find_submesh_by_name(
    const nane::CharacterMeshBuildResult& mesh,
    const std::string_view name) noexcept {
    for (const auto& sub : mesh.submeshes) {
        if (sub.name == name) {
            return &sub;
        }
    }
    return nullptr;
}

[[nodiscard]] const nane::BakedPbrTextureSet* find_baked_texture_by_slot(
    const std::vector<nane::BakedPbrTextureSet>& textures,
    const std::string_view slot_name) noexcept {
    for (const auto& tex : textures) {
        if (tex.slot_name == slot_name) {
            return &tex;
        }
    }
    return nullptr;
}

[[nodiscard]] glm::vec3 skeleton_bind_model_pos(
    const nane::CookedSkeletonAsset& skel,
    const std::size_t bone_idx) noexcept {
    return glm::vec3(glm::inverse(skel.bones[bone_idx].inverse_bind_matrix)[3]);
}

bool test_scalp_attachment_and_exposed_skin() {
    for (const auto gender : {nane::CharacterGender::female, nane::CharacterGender::male}) {
        auto pkg = nane::make_default_character_package("hairline", "Hairline");
        pkg.body.gender = gender;
        pkg.wardrobe.hair_style = nane::HairStyle::short_crop;
        pkg.wardrobe.groom.density = 0.25F;
        pkg.sculpt_strokes.push_back({.local_center = {0.F, pkg.body.height_meters, 0.F},
            .radius = 0.12F, .strength = 0.6F, .mirror_x = false});
        auto mesh = nane::build_character_mesh(pkg);
        const auto* hair = find_submesh_by_name(mesh, "hair");
        const auto* skin = find_submesh_by_name(mesh, "skin");
        NANE_EXPECT(hair && skin, "Expected groom and skin on both templates");
        const auto eye = skeleton_bind_model_pos(mesh.skeleton, 43);
        auto center = skeleton_bind_model_pos(mesh.skeleton, 6);
        center.y = eye.y;
        // Each short crop ribbon has five quads. Check a sample across the
        // whole scalp, including the sculpted crown, against the visible skin.
        std::vector<glm::vec3> roots;
        for (std::uint32_t i = 0; i + 1U < hair->index_count; i += 30U * 23U) {
            const auto& left = mesh.vertices[mesh.indices[hair->first_index + i]];
            if (left.texcoord[0] >= 361.F) break; // First facial groom column.
            const auto& right = mesh.vertices[mesh.indices[hair->first_index + i + 1]];
            const auto& a = left.position;
            const auto& b = right.position;
            roots.push_back(0.5F * (glm::vec3(a[0], a[1], a[2]) + glm::vec3(b[0], b[1], b[2])));
        }
        NANE_EXPECT(roots.size() > 50, "Expected broad coverage for scalp attachment samples");
        const auto skin_submesh = *skin;
        mesh.submeshes = {skin_submesh};
        const auto cropped = nane::bake_character_textures(pkg, mesh, 128);
        pkg.wardrobe.hair_style = nane::HairStyle::bald;
        const auto bald = nane::bake_character_textures(pkg, mesh, 128);
        NANE_EXPECT(cropped.size() == 1 && bald.size() == 1 &&
            cropped[0].base_color_rgba == bald[0].base_color_rgba &&
            cropped[0].metallic_roughness_rgba == bald[0].metallic_roughness_rgba,
            "A hairstyle must preserve the scalp skin pigment, roughness and AO");
        nane::CharacterSurfacePicker picker;
        std::string error;
        NANE_EXPECT(picker.build(std::move(mesh), error), error);
        for (const auto root : roots) {
            const auto outward = glm::normalize(root - center);
            const auto hit = picker.pick(root + 0.002F * outward, -outward, {});
            NANE_EXPECT(hit && glm::length(hit->bind_position - root) < 0.00005F,
                "A scalp root must lie on the visible, sculpted skin triangle");
        }
    }
    return true;
}

[[nodiscard]] std::uint16_t dominant_bone_of(
    const nane::CookedSkinVertex& sv) noexcept {
    std::uint16_t best_joint = sv.joints[0];
    float best_weight = -1.0F;
    for (std::size_t k = 0U; k < 4U; ++k) {
        if (sv.weights[k] > best_weight) {
            best_weight = sv.weights[k];
            best_joint = sv.joints[k];
        }
    }
    return best_joint;
}

[[nodiscard]] bool is_arm_or_hand_bone(const std::uint16_t joint) noexcept {
    switch (joint) {
    case 9U:
    case 10U:
    case 11U:
    case 12U:
    case 13U:
    case 14U:
    case 17U:
    case 18U:
    case 19U:
    case 20U:
    case 21U:
    case 22U:
    case 32U:
    case 34U:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool is_hand_finger_bone(const std::uint16_t joint) noexcept {
    switch (joint) {
    case 10U:
    case 11U:
    case 12U:
    case 13U:
    case 14U:
    case 18U:
    case 19U:
    case 20U:
    case 21U:
    case 22U:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool is_footwear_zone(const std::uint8_t zone_raw) noexcept {
    const auto z = static_cast<nane::GarmentZoneId>(zone_raw);
    return z == nane::GarmentZoneId::boot_upper ||
           z == nane::GarmentZoneId::boot_toe_heel ||
           z == nane::GarmentZoneId::boot_tongue_laces ||
           z == nane::GarmentZoneId::boot_sole_welt;
}

[[nodiscard]] bool is_glove_zone(
    const std::uint8_t zone_raw,
    const nane::CookedSkinVertex& sv) noexcept {
    const auto z = static_cast<nane::GarmentZoneId>(zone_raw);
    if (z == nane::GarmentZoneId::glove_dorsal ||
        z == nane::GarmentZoneId::glove_palm ||
        z == nane::GarmentZoneId::glove_knuckle) {
        return true;
    }
    if (z == nane::GarmentZoneId::cuff_hem_rib) {
        return is_arm_or_hand_bone(dominant_bone_of(sv));
    }
    return false;
}

[[nodiscard]] bool verify_wardrobe_mesh_integrity(
    const nane::CharacterMeshBuildResult& mesh,
    const nane::CharacterWardrobeSpec& spec,
    const nane::CharacterGender gender,
    const std::string& label) {
    NANE_EXPECT(mesh.skeleton.bones.size() == nane::character_total_bone_count,
               label + ": Expected 50-bone skeleton");
    NANE_EXPECT(!mesh.vertices.empty(), label + ": Mesh vertices must not be empty");
    NANE_EXPECT(mesh.vertices.size() == mesh.skin_vertices.size(),
               label + ": skin_vertices size mismatch");
    NANE_EXPECT(mesh.vertex_paint_targets.size() == mesh.vertices.size(),
               label + ": vertex_paint_targets size mismatch");
    NANE_EXPECT(mesh.vertex_garment_zones.size() == mesh.vertices.size(),
               label + ": vertex_garment_zones size mismatch");
    NANE_EXPECT(mesh.vertex_garment_ao.size() == mesh.vertices.size(),
               label + ": vertex_garment_ao size mismatch");
    NANE_EXPECT(mesh.vertex_garment_curv.size() == mesh.vertices.size(),
               label + ": vertex_garment_curv size mismatch");
    NANE_EXPECT(!mesh.indices.empty() && (mesh.indices.size() % 3U) == 0U,
               label + ": Index buffer must be non-empty triangle list");

    NANE_EXPECT(std::isfinite(mesh.bounds_min.x) &&
               std::isfinite(mesh.bounds_min.y) &&
               std::isfinite(mesh.bounds_min.z) &&
               std::isfinite(mesh.bounds_max.x) &&
               std::isfinite(mesh.bounds_max.y) &&
               std::isfinite(mesh.bounds_max.z),
               label + ": Mesh bounds must be finite");
    NANE_EXPECT(mesh.bounds_min.y >= -0.02F,
               label + ": Mesh bounds_min.y must remain grounded >= -0.02 (got " +
               std::to_string(mesh.bounds_min.y) + ")");

    for (std::size_t vi = 0U; vi < mesh.vertices.size(); ++vi) {
        const auto& v = mesh.vertices[vi];
        const bool finite_pos =
            std::isfinite(v.position[0]) &&
            std::isfinite(v.position[1]) &&
            std::isfinite(v.position[2]);
        const bool finite_nrm =
            std::isfinite(v.normal[0]) &&
            std::isfinite(v.normal[1]) &&
            std::isfinite(v.normal[2]);
        const bool finite_tan =
            std::isfinite(v.tangent[0]) &&
            std::isfinite(v.tangent[1]) &&
            std::isfinite(v.tangent[2]) &&
            std::isfinite(v.tangent[3]);
        const bool finite_uv =
            std::isfinite(v.texcoord[0]) &&
            std::isfinite(v.texcoord[1]);
        NANE_EXPECT(finite_pos && finite_nrm && finite_tan && finite_uv,
                   label + ": Non-finite vertex attribute detected");

        const float n_len = std::hypot(v.normal[0], v.normal[1], v.normal[2]);
        const float t_len = std::hypot(v.tangent[0], v.tangent[1], v.tangent[2]);
        NANE_EXPECT(n_len >= 0.95F && n_len <= 1.05F,
                   label + ": Vertex normal must be unit length");
        NANE_EXPECT(t_len >= 0.95F && t_len <= 1.05F,
                   label + ": Vertex tangent must be unit length");

        const auto& sv = mesh.skin_vertices[vi];
        float w_sum = 0.0F;
        for (std::size_t k = 0U; k < 4U; ++k) {
            NANE_EXPECT(sv.joints[k] < nane::character_total_bone_count,
                       label + ": Skin joint index >= 50");
            NANE_EXPECT(std::isfinite(sv.weights[k]) && sv.weights[k] >= 0.0F,
                       label + ": Invalid skin weight");
            w_sum += sv.weights[k];
        }
        NANE_EXPECT(w_sum >= 0.99F && w_sum <= 1.01F,
                   label + ": Skin weights must sum to 1.0");

        const float ao = mesh.vertex_garment_ao[vi];
        const float curv = mesh.vertex_garment_curv[vi];
        NANE_EXPECT(std::isfinite(ao) && ao >= 0.0F && ao <= 1.0F,
                   label + ": vertex_garment_ao out of [0, 1]");
        NANE_EXPECT(std::isfinite(curv) && curv >= 0.0F && curv <= 1.0F,
                   label + ": vertex_garment_curv out of [0, 1]");
    }

    for (const std::uint32_t idx : mesh.indices) {
        NANE_EXPECT(idx < mesh.vertices.size(), label + ": Mesh index out of bounds");
    }

    for (const auto& sub : mesh.submeshes) {
        NANE_EXPECT(static_cast<std::size_t>(sub.first_index) +
                   static_cast<std::size_t>(sub.index_count) <= mesh.indices.size(),
                   label + ": Submesh index range exceeds mesh.indices");
        NANE_EXPECT((sub.index_count % 3U) == 0U,
                   label + ": Submesh index_count must be divisible by 3");

        if (sub.name != "outfit_primary" && sub.name != "outfit_secondary") {
            continue;
        }
        NANE_EXPECT(sub.index_count > 0U, label + ": Outfit submesh has zero triangles");

        float footwear_min_y = std::numeric_limits<float>::max();
        std::size_t footwear_verts = 0U;
        float min_ao = 1.0F;
        float max_ao = 0.0F;
        float min_curv = 1.0F;
        float max_curv = 0.0F;
        const std::size_t idx_end =
            static_cast<std::size_t>(sub.first_index) + static_cast<std::size_t>(sub.index_count);
        for (std::size_t ii = sub.first_index; ii < idx_end; ++ii) {
            const std::uint32_t vi = mesh.indices[ii];
            const auto& v = mesh.vertices[vi];
            NANE_EXPECT(v.texcoord[0] >= 0.0F && v.texcoord[0] <= 1.0F &&
                       v.texcoord[1] >= 0.0F && v.texcoord[1] <= 1.0F,
                       label + ": Outfit UV out of [0, 1] in " + sub.name);
            NANE_EXPECT(mesh.vertex_garment_zones[vi] !=
                       static_cast<std::uint8_t>(nane::GarmentZoneId::none),
                       label + ": Outfit vertex missing GarmentZoneId in " + sub.name);
            const float v_ao = mesh.vertex_garment_ao[vi];
            const float v_curv = mesh.vertex_garment_curv[vi];
            NANE_EXPECT(v_ao >= 0.05F && v_ao <= 1.0F,
                       label + ": Outfit vertex AO out of range in " + sub.name);
            min_ao = (std::min)(min_ao, v_ao);
            max_ao = (std::max)(max_ao, v_ao);
            min_curv = (std::min)(min_curv, v_curv);
            max_curv = (std::max)(max_curv, v_curv);
            if (is_footwear_zone(mesh.vertex_garment_zones[vi])) {
                footwear_min_y = (std::min)(footwear_min_y, v.position[1]);
                ++footwear_verts;
            }
        }
        if (sub.index_count >= 300U) {
            NANE_EXPECT(max_ao > min_ao && max_curv > min_curv,
                       label + ": Outfit vertex AO/curvature must vary across " + sub.name);
        }

        if (sub.name == "outfit_secondary" &&
            spec.footwear_style != nane::FootwearStyle::barefoot) {
            NANE_EXPECT(footwear_verts > 0U,
                       label + ": Expected footwear vertices when footwear != barefoot");
            NANE_EXPECT(footwear_min_y >= -0.02F && footwear_min_y <= 0.05F,
                       label + ": Footwear sole must sit grounded near floor Y=0 (min_y=" +
                       std::to_string(footwear_min_y) + ")");
        }
    }

    const bool expect_primary =
        spec.top_style != nane::TopGarmentStyle::none ||
        spec.hair_style == nane::HairStyle::hood ||
        (spec.studio_underwear && gender == nane::CharacterGender::female);
    const bool expect_secondary =
        spec.bottom_style != nane::BottomGarmentStyle::none ||
        spec.studio_underwear ||
        spec.footwear_style != nane::FootwearStyle::barefoot ||
        spec.has_belt ||
        spec.has_gloves ||
        spec.has_pauldrons ||
        spec.has_cape;
    if (expect_primary) {
        const auto* sub1 = find_submesh_by_name(mesh, "outfit_primary");
        NANE_EXPECT(sub1 != nullptr && sub1->index_count > 0U,
                   label + ": Missing expected outfit_primary submesh");
    }
    if (expect_secondary) {
        const auto* sub2 = find_submesh_by_name(mesh, "outfit_secondary");
        NANE_EXPECT(sub2 != nullptr && sub2->index_count > 0U,
                   label + ": Missing expected outfit_secondary submesh");
    }

    return true;
}

[[nodiscard]] float compute_calf_mean_radius(
    const nane::CharacterMeshBuildResult& mesh,
    const nane::CharacterSubmeshBuild& sub,
    const bool filter_trouser_zone) noexcept {
    const glm::vec3 thigh_l = skeleton_bind_model_pos(mesh.skeleton, 23U);
    const glm::vec3 shin_l = skeleton_bind_model_pos(mesh.skeleton, 24U);
    const glm::vec3 foot_l = skeleton_bind_model_pos(mesh.skeleton, 25U);
    const glm::vec3 thigh_r = skeleton_bind_model_pos(mesh.skeleton, 27U);
    const glm::vec3 shin_r = skeleton_bind_model_pos(mesh.skeleton, 28U);
    const glm::vec3 foot_r = skeleton_bind_model_pos(mesh.skeleton, 29U);

    std::vector<std::uint8_t> seen(mesh.vertices.size(), 0U);
    double sum_r = 0.0;
    std::size_t count = 0U;

    const std::size_t idx_end =
        static_cast<std::size_t>(sub.first_index) + static_cast<std::size_t>(sub.index_count);
    for (std::size_t ii = sub.first_index; ii < idx_end && ii < mesh.indices.size(); ++ii) {
        const std::uint32_t vi = mesh.indices[ii];
        if (vi >= mesh.vertices.size() || seen[vi] != 0U) {
            continue;
        }
        seen[vi] = 1U;
        if (filter_trouser_zone &&
            mesh.vertex_garment_zones[vi] !=
                static_cast<std::uint8_t>(nane::GarmentZoneId::trouser_leg)) {
            continue;
        }
        const auto& pos_arr = mesh.vertices[vi].position;
        if (pos_arr[1] < 0.22F || pos_arr[1] > 0.45F || std::abs(pos_arr[0]) > 0.28F) {
            continue;
        }
        const bool is_left = (pos_arr[0] >= 0.0F);
        const glm::vec3& foot_p = is_left ? foot_l : foot_r;
        const glm::vec3& shin_p = is_left ? shin_l : shin_r;
        const glm::vec3& thigh_p = is_left ? thigh_l : thigh_r;

        glm::vec2 axis_xz(shin_p.x, shin_p.z);
        if (pos_arr[1] <= shin_p.y) {
            const float denom = (std::max)(1.0e-4F, shin_p.y - foot_p.y);
            const float t = std::clamp((pos_arr[1] - foot_p.y) / denom, 0.0F, 1.0F);
            axis_xz = glm::mix(
                glm::vec2(foot_p.x, foot_p.z),
                glm::vec2(shin_p.x, shin_p.z),
                t);
        } else {
            const float denom = (std::max)(1.0e-4F, thigh_p.y - shin_p.y);
            const float t = std::clamp((pos_arr[1] - shin_p.y) / denom, 0.0F, 1.0F);
            axis_xz = glm::mix(
                glm::vec2(shin_p.x, shin_p.z),
                glm::vec2(thigh_p.x, thigh_p.z),
                t);
        }
        sum_r += static_cast<double>(std::hypot(pos_arr[0] - axis_xz.x, pos_arr[2] - axis_xz.y));
        ++count;
    }

    return count > 0U ? static_cast<float>(sum_r / static_cast<double>(count)) : -1.0F;
}

struct TexelZoneCoverage final {
    bool covered = false;
    std::uint8_t zone = 0U;
};

[[nodiscard]] std::vector<TexelZoneCoverage> rasterize_submesh_coverage(
    const nane::CharacterMeshBuildResult& mesh,
    const nane::CharacterSubmeshBuild& sub,
    const std::uint32_t res) {
    const std::size_t pixel_count = static_cast<std::size_t>(res) * static_cast<std::size_t>(res);
    std::vector<TexelZoneCoverage> grid(pixel_count);
    const float fres = static_cast<float>(res);
    const std::size_t idx_end =
        static_cast<std::size_t>(sub.first_index) + static_cast<std::size_t>(sub.index_count);

    for (std::size_t ii = sub.first_index; ii + 2U < idx_end && ii + 2U < mesh.indices.size(); ii += 3U) {
        const std::uint32_t i0 = mesh.indices[ii + 0U];
        const std::uint32_t i1 = mesh.indices[ii + 1U];
        const std::uint32_t i2 = mesh.indices[ii + 2U];
        if (i0 >= mesh.vertices.size() ||
            i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        const auto& v0 = mesh.vertices[i0];
        const auto& v1 = mesh.vertices[i1];
        const auto& v2 = mesh.vertices[i2];

        const glm::vec2 p0(v0.texcoord[0] * fres, (1.0F - v0.texcoord[1]) * fres);
        const glm::vec2 p1(v1.texcoord[0] * fres, (1.0F - v1.texcoord[1]) * fres);
        const glm::vec2 p2(v2.texcoord[0] * fres, (1.0F - v2.texcoord[1]) * fres);

        const float area2 = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
        if (std::abs(area2) <= 1.0e-5F) {
            continue;
        }
        const float inv_area2 = 1.0F / area2;

        const int x0 = std::clamp(
            static_cast<int>(std::floor((std::min)(p0.x, (std::min)(p1.x, p2.x)))),
            0, static_cast<int>(res) - 1);
        const int x1 = std::clamp(
            static_cast<int>(std::ceil((std::max)(p0.x, (std::max)(p1.x, p2.x)))),
            0, static_cast<int>(res) - 1);
        const int y0 = std::clamp(
            static_cast<int>(std::floor((std::min)(p0.y, (std::min)(p1.y, p2.y)))),
            0, static_cast<int>(res) - 1);
        const int y1 = std::clamp(
            static_cast<int>(std::ceil((std::max)(p0.y, (std::max)(p1.y, p2.y)))),
            0, static_cast<int>(res) - 1);

        const std::uint8_t z0 = mesh.vertex_garment_zones[i0];
        const std::uint8_t z1 = mesh.vertex_garment_zones[i1];
        const std::uint8_t z2 = mesh.vertex_garment_zones[i2];

        for (int py = y0; py <= y1; ++py) {
            const float cy = static_cast<float>(py) + 0.5F;
            for (int px = x0; px <= x1; ++px) {
                const float cx = static_cast<float>(px) + 0.5F;
                const float w0 = ((p1.x - cx) * (p2.y - cy) - (p1.y - cy) * (p2.x - cx)) * inv_area2;
                const float w1 = ((p2.x - cx) * (p0.y - cy) - (p2.y - cy) * (p0.x - cx)) * inv_area2;
                const float w2 = 1.0F - w0 - w1;
                if (w0 < -1.0e-3F || w1 < -1.0e-3F || w2 < -1.0e-3F) {
                    continue;
                }
                const std::uint8_t dom_z = (w0 >= w1 && w0 >= w2) ? z0 : ((w1 >= w2) ? z1 : z2);
                const std::size_t cell_idx =
                    static_cast<std::size_t>(py) * res + static_cast<std::size_t>(px);
                grid[cell_idx] = TexelZoneCoverage{true, dom_z};
            }
        }
    }
    return grid;
}

bool test_production_wardrobe_geometry_materials_and_uv_isolation() {
    // 1 & 2. Default CharacterWardrobeSpec invariants & valid studio_underwear on both genders.
    const nane::CharacterWardrobeSpec default_spec{};
    NANE_EXPECT(default_spec.top_style == nane::TopGarmentStyle::none &&
               default_spec.bottom_style == nane::BottomGarmentStyle::none &&
               default_spec.footwear_style == nane::FootwearStyle::barefoot &&
               !default_spec.has_belt &&
               default_spec.studio_underwear,
               "Default CharacterWardrobeSpec invariants violated");

    for (const nane::CharacterGender gender :
         {nane::CharacterGender::female, nane::CharacterGender::male}) {
        const std::string g_label =
            (gender == nane::CharacterGender::female) ? "female" : "male";
        nane::CharacterPackage def_pkg = nane::make_default_character_package(
            "wardrobe_def_" + g_label, "Wardrobe Def " + g_label);
        def_pkg.body.gender = gender;
        nane::sanitize_character_package(def_pkg);
        NANE_EXPECT(def_pkg.wardrobe.top_style == nane::TopGarmentStyle::none &&
                   def_pkg.wardrobe.bottom_style == nane::BottomGarmentStyle::none &&
                   def_pkg.wardrobe.footwear_style == nane::FootwearStyle::barefoot &&
                   !def_pkg.wardrobe.has_belt &&
                   def_pkg.wardrobe.studio_underwear,
                   g_label + ": make_default_character_package must preserve wardrobe defaults");

        const auto def_mesh = nane::build_character_mesh(def_pkg);
        if (!verify_wardrobe_mesh_integrity(
                def_mesh, def_pkg.wardrobe, gender, g_label + "_default_underwear")) {
            return false;
        }
        const auto* uw_sec = find_submesh_by_name(def_mesh, "outfit_secondary");
        NANE_EXPECT(uw_sec != nullptr && uw_sec->index_count > 0U,
                   g_label + ": Default studio_underwear must emit outfit_secondary briefs");
        bool has_uw_bottom = false;
        for (std::size_t ii = uw_sec->first_index;
             ii < static_cast<std::size_t>(uw_sec->first_index) + uw_sec->index_count;
             ++ii) {
            if (def_mesh.vertex_garment_zones[def_mesh.indices[ii]] ==
                static_cast<std::uint8_t>(nane::GarmentZoneId::underwear_bottom)) {
                has_uw_bottom = true;
                break;
            }
        }
        NANE_EXPECT(has_uw_bottom, g_label + ": Missing underwear_bottom zone on default character");

        if (gender == nane::CharacterGender::female) {
            const auto* uw_prim = find_submesh_by_name(def_mesh, "outfit_primary");
            NANE_EXPECT(uw_prim != nullptr && uw_prim->index_count > 0U,
                       "female: Default studio_underwear must emit outfit_primary top");
            bool has_uw_top = false;
            for (std::size_t ii = uw_prim->first_index;
                 ii < static_cast<std::size_t>(uw_prim->first_index) + uw_prim->index_count;
                 ++ii) {
                if (def_mesh.vertex_garment_zones[def_mesh.indices[ii]] ==
                    static_cast<std::uint8_t>(nane::GarmentZoneId::underwear_top)) {
                    has_uw_top = true;
                    break;
                }
            }
            NANE_EXPECT(has_uw_top, "female: Missing underwear_top zone on default character");
        }
    }

    // 1 & 3. Full combination matrix across BOTH female and male covering every top, bottom,
    //        footwear style, material preset, and accessory.
    struct OutfitComboSpec {
        const char* name;
        nane::TopGarmentStyle top;
        nane::BottomGarmentStyle bottom;
        nane::FootwearStyle footwear;
        nane::HairStyle hair;
        nane::OutfitMaterialPreset primary_mat;
        nane::OutfitMaterialPreset secondary_mat;
        bool belt;
        bool gloves;
        bool pauldrons;
        bool cape;
        bool underwear;
    };
    constexpr std::array<OutfitComboSpec, 7U> combos{{
        {
            "studio_underwear",
            nane::TopGarmentStyle::none,
            nane::BottomGarmentStyle::none,
            nane::FootwearStyle::barefoot,
            nane::HairStyle::short_crop,
            nane::OutfitMaterialPreset::tactical_weave,
            nane::OutfitMaterialPreset::leather,
            false, false, false, false, true,
        },
        {
            "tunic_skirt_boots_belt",
            nane::TopGarmentStyle::tunic,
            nane::BottomGarmentStyle::skirt,
            nane::FootwearStyle::boots,
            nane::HairStyle::ponytail,
            nane::OutfitMaterialPreset::cloth_linen,
            nane::OutfitMaterialPreset::leather,
            true, false, false, false, true,
        },
        {
            "jacket_trousers_sneakers_belt",
            nane::TopGarmentStyle::jacket,
            nane::BottomGarmentStyle::trousers,
            nane::FootwearStyle::sneakers,
            nane::HairStyle::bob,
            nane::OutfitMaterialPreset::leather,
            nane::OutfitMaterialPreset::denim,
            true, false, false, false, true,
        },
        {
            "trench_cargo_combat_belt_gloves",
            nane::TopGarmentStyle::trench_coat,
            nane::BottomGarmentStyle::cargo_pants,
            nane::FootwearStyle::combat_boots,
            nane::HairStyle::short_crop,
            nane::OutfitMaterialPreset::leather,
            nane::OutfitMaterialPreset::cloth_linen,
            true, true, false, false, true,
        },
        {
            "hoodie_shorts_combat_hood_gloves",
            nane::TopGarmentStyle::hoodie,
            nane::BottomGarmentStyle::shorts,
            nane::FootwearStyle::combat_boots,
            nane::HairStyle::hood,
            nane::OutfitMaterialPreset::tactical_weave,
            nane::OutfitMaterialPreset::cloth_linen,
            false, true, false, false, true,
        },
        {
            "cuirass_greaves_full_kit",
            nane::TopGarmentStyle::armor_cuirass,
            nane::BottomGarmentStyle::tactical_greaves,
            nane::FootwearStyle::greave_boots,
            nane::HairStyle::spiky,
            nane::OutfitMaterialPreset::brushed_steel,
            nane::OutfitMaterialPreset::cloth_linen,
            true, true, true, true, true,
        },
        {
            "gilded_tunic_trousers",
            nane::TopGarmentStyle::tunic,
            nane::BottomGarmentStyle::trousers,
            nane::FootwearStyle::boots,
            nane::HairStyle::mohawk,
            nane::OutfitMaterialPreset::gilded_plate,
            nane::OutfitMaterialPreset::tactical_weave,
            false, false, false, false, true,
        },
    }};

    for (const nane::CharacterGender gender :
         {nane::CharacterGender::female, nane::CharacterGender::male}) {
        const std::string g_label =
            (gender == nane::CharacterGender::female) ? "female" : "male";
        for (const OutfitComboSpec& c : combos) {
            nane::CharacterPackage pkg = nane::make_default_character_package(
                "combo_" + g_label + "_" + c.name, c.name);
            pkg.body.gender = gender;
            pkg.wardrobe.top_style = c.top;
            pkg.wardrobe.bottom_style = c.bottom;
            pkg.wardrobe.footwear_style = c.footwear;
            pkg.wardrobe.hair_style = c.hair;
            pkg.wardrobe.primary_material = c.primary_mat;
            pkg.wardrobe.secondary_material = c.secondary_mat;
            pkg.wardrobe.has_belt = c.belt;
            pkg.wardrobe.has_gloves = c.gloves;
            pkg.wardrobe.has_pauldrons = c.pauldrons;
            pkg.wardrobe.has_cape = c.cape;
            pkg.wardrobe.studio_underwear = c.underwear;

            const auto mesh = nane::build_character_mesh(pkg);
            if (gender == nane::CharacterGender::female &&
                (c.top == nane::TopGarmentStyle::trench_coat || c.top == nane::TopGarmentStyle::hoodie ||
                 c.top == nane::TopGarmentStyle::jacket || c.top == nane::TopGarmentStyle::tunic)) {
                // Probe both rear armholes and the upper sleeve in the template bind pose.
                for (const float sign : {-1.0F, 1.0F}) {
                    const auto back = nane::raycast_character_mesh(
                        mesh, {sign * 0.183F, 1.40F, -0.60F}, {0.0F, 0.0F, 1.0F});
                    const auto side = nane::raycast_character_mesh(
                        mesh, {sign * 0.70F, 1.47F, -0.014F}, {-sign, 0.0F, 0.0F});
                    NANE_EXPECT(back.hit && back.target == nane::CharacterPaintTarget::outfit_primary &&
                               side.hit && side.target == nane::CharacterPaintTarget::outfit_primary &&
                               back.position.z < 0.0F && sign * side.position.x > 0.10F,
                               std::string(nane::to_token(c.top)) + " sleeves must cover both shoulders");
                }
            }
            if (!verify_wardrobe_mesh_integrity(
                    mesh, pkg.wardrobe, gender, g_label + "/" + c.name)) {
                return false;
            }
        }
    }

    // Adding an accessory must preserve paint coordinates on the existing garment.
    {
        auto pkg = nane::make_default_character_package("atlas", "Wardrobe Atlas");
        pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::trousers;
        const auto before = nane::build_character_mesh(pkg);
        pkg.wardrobe.has_gloves = true;
        const auto after = nane::build_character_mesh(pkg);
        const auto* trousers = find_submesh_by_name(before,"outfit_secondary");
        const auto* layered = find_submesh_by_name(after,"outfit_secondary");
        NANE_EXPECT(trousers && layered && layered->index_count > trousers->index_count,
                   "Imported gloves must add geometry to the outfit");
        for (unsigned i = 0; i < trousers->index_count; ++i) {
            const auto& a = before.vertices[before.indices[trousers->first_index+i]];
            const auto& b = after.vertices[after.indices[layered->first_index+i]];
            NANE_EXPECT(a.texcoord == b.texcoord && a.position == b.position,
                       "Toggling gloves must preserve jeans geometry and paint UVs");
        }
    }

    // 4. Glove fix regression: imported gloves (>= 1500 vertices) preserving distal
    //    fingertip reach (NO hand amputation!).
    for (const nane::CharacterGender gender :
         {nane::CharacterGender::female, nane::CharacterGender::male}) {
        const std::string g_label =
            (gender == nane::CharacterGender::female) ? "female" : "male";

        nane::CharacterPackage bare_pkg = nane::make_default_character_package(
            "glove_bare_" + g_label, "Bare");
        bare_pkg.body.gender = gender;
        bare_pkg.wardrobe.studio_underwear = false;
        bare_pkg.wardrobe.occlude_covered_body = false;
        const auto bare_mesh = nane::build_character_mesh(bare_pkg);

        const auto* bare_skin = find_submesh_by_name(bare_mesh, "skin");
        NANE_EXPECT(bare_skin != nullptr, g_label + ": Missing bare skin submesh");
        float bare_max_left_x = 0.0F;
        float bare_max_right_abs_x = 0.0F;
        for (std::size_t ii = bare_skin->first_index;
             ii < static_cast<std::size_t>(bare_skin->first_index) + bare_skin->index_count;
             ++ii) {
            const std::uint32_t vi = bare_mesh.indices[ii];
            if (!is_hand_finger_bone(dominant_bone_of(bare_mesh.skin_vertices[vi]))) {
                continue;
            }
            const float px = bare_mesh.vertices[vi].position[0];
            if (px >= 0.0F) {
                bare_max_left_x = (std::max)(bare_max_left_x, px);
            } else {
                bare_max_right_abs_x = (std::max)(bare_max_right_abs_x, -px);
            }
        }

        nane::CharacterPackage gloved_pkg = nane::make_default_character_package(
            "glove_on_" + g_label, "Gloved");
        gloved_pkg.body.gender = gender;
        gloved_pkg.wardrobe.top_style = nane::TopGarmentStyle::trench_coat;
        gloved_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::cargo_pants;
        gloved_pkg.wardrobe.footwear_style = nane::FootwearStyle::combat_boots;
        gloved_pkg.wardrobe.has_belt = true;
        gloved_pkg.wardrobe.has_gloves = true;
        const auto gloved_mesh = nane::build_character_mesh(gloved_pkg);

        const auto* sec_sub = find_submesh_by_name(gloved_mesh, "outfit_secondary");
        NANE_EXPECT(sec_sub != nullptr, g_label + ": Missing outfit_secondary on gloved character");

        std::vector<std::uint8_t> seen(gloved_mesh.vertices.size(), 0U);
        std::size_t glove_vertex_count = 0U;
        std::size_t dorsal_count = 0U;
        std::size_t palm_count = 0U;
        std::size_t knuckle_count = 0U;
        float glove_max_left_x = 0.0F;
        float glove_max_right_abs_x = 0.0F;

        const std::size_t idx_end =
            static_cast<std::size_t>(sec_sub->first_index) + sec_sub->index_count;
        for (std::size_t ii = sec_sub->first_index; ii < idx_end; ++ii) {
            const std::uint32_t vi = gloved_mesh.indices[ii];
            if (seen[vi] != 0U) {
                continue;
            }
            seen[vi] = 1U;
            const std::uint8_t z_raw = gloved_mesh.vertex_garment_zones[vi];
            if (!is_glove_zone(z_raw, gloved_mesh.skin_vertices[vi])) {
                continue;
            }
            ++glove_vertex_count;
            const auto z = static_cast<nane::GarmentZoneId>(z_raw);
            if (z == nane::GarmentZoneId::glove_dorsal) ++dorsal_count;
            if (z == nane::GarmentZoneId::glove_palm) ++palm_count;
            if (z == nane::GarmentZoneId::glove_knuckle) ++knuckle_count;

            const float px = gloved_mesh.vertices[vi].position[0];
            if (px >= 0.0F) {
                glove_max_left_x = (std::max)(glove_max_left_x, px);
            } else {
                glove_max_right_abs_x = (std::max)(glove_max_right_abs_x, -px);
            }
        }

        const glm::vec3 middle_l = skeleton_bind_model_pos(gloved_mesh.skeleton, 13U);
        const glm::vec3 middle_r = skeleton_bind_model_pos(gloved_mesh.skeleton, 21U);

        NANE_EXPECT(glove_vertex_count >= 1500U,
                   g_label + ": Gloves must contain >= 1500 authored mesh vertices (got " +
                   std::to_string(glove_vertex_count) + ")");
        NANE_EXPECT(dorsal_count > 0U && palm_count > 0U && knuckle_count > 0U,
                   g_label + ": Gloves must partition into dorsal, palm, and knuckle zones");
        NANE_EXPECT(glove_max_left_x >= middle_l.x - 0.01F &&
                   glove_max_right_abs_x >= std::abs(middle_r.x) - 0.01F,
                   g_label + ": Gloved fingertips must reach skeletal Middle_L/R tips");
        NANE_EXPECT(glove_max_left_x >= bare_max_left_x - 0.01F &&
                   glove_max_right_abs_x >= bare_max_right_abs_x - 0.01F,
                   g_label + ": Gloves must match bare fingertip reach without amputation");
    }

    // 5. Trouser drape vs bare leg around calf/shin (y in [0.22, 0.45]).
    for (const nane::CharacterGender gender :
         {nane::CharacterGender::female, nane::CharacterGender::male}) {
        const std::string g_label =
            (gender == nane::CharacterGender::female) ? "female" : "male";

        nane::CharacterPackage bare_pkg = nane::make_default_character_package(
            "drape_bare_" + g_label, "Drape Bare");
        bare_pkg.body.gender = gender;
        bare_pkg.wardrobe.studio_underwear = false;
        bare_pkg.wardrobe.occlude_covered_body = false;
        const auto bare_mesh = nane::build_character_mesh(bare_pkg);
        const auto* bare_skin = find_submesh_by_name(bare_mesh, "skin");
        NANE_EXPECT(bare_skin != nullptr, g_label + ": Missing skin submesh for drape baseline");
        const float bare_calf_r = compute_calf_mean_radius(bare_mesh, *bare_skin, false);
        NANE_EXPECT(bare_calf_r > 0.02F, g_label + ": Failed sampling bare calf skin vertices");

        for (const nane::BottomGarmentStyle pant_style :
             {nane::BottomGarmentStyle::trousers, nane::BottomGarmentStyle::cargo_pants}) {
            nane::CharacterPackage pants_pkg = nane::make_default_character_package(
                "drape_pants_" + g_label, "Drape Pants");
            pants_pkg.body.gender = gender;
            pants_pkg.wardrobe.top_style = nane::TopGarmentStyle::jacket;
            pants_pkg.wardrobe.bottom_style = pant_style;
            pants_pkg.wardrobe.footwear_style = nane::FootwearStyle::barefoot;
            const auto pants_mesh = nane::build_character_mesh(pants_pkg);
            const auto* pants_sub = find_submesh_by_name(pants_mesh, "outfit_secondary");
            NANE_EXPECT(pants_sub != nullptr,
                       g_label + ": Missing outfit_secondary for trouser drape check");
            const float pants_calf_r = compute_calf_mean_radius(pants_mesh, *pants_sub, true);
            NANE_EXPECT(pants_calf_r > bare_calf_r + 0.005F,
                       g_label + ": " + std::string(nane::to_token(pant_style)) +
                       " calf radius (" + std::to_string(pants_calf_r) +
                       " m) must exceed bare skin (" + std::to_string(bare_calf_r) +
                       " m) with genuine cloth drape");
        }
    }

    // 6. Cooked .nanematerial.json validation (occlusion_in_metallic_roughness, double_sided,
    //    metallic = 1.0, roughness = 1.0).
    {
        ScopedTempDir tmp("nane_wardrobe_cook_mat");
        nane::CharacterPackage cook_pkg = nane::make_default_character_package(
            "wardrobe_cook", "Wardrobe Cook");
        cook_pkg.body.gender = nane::CharacterGender::male;
        cook_pkg.wardrobe.top_style = nane::TopGarmentStyle::trench_coat;
        cook_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::cargo_pants;
        cook_pkg.wardrobe.footwear_style = nane::FootwearStyle::combat_boots;
        cook_pkg.wardrobe.primary_material = nane::OutfitMaterialPreset::leather;
        cook_pkg.wardrobe.secondary_material = nane::OutfitMaterialPreset::cloth_linen;
        cook_pkg.wardrobe.has_belt = true;
        cook_pkg.wardrobe.has_gloves = true;
        cook_pkg.wardrobe.wear_and_tear = 0.45F;

        nane::CharacterCookOptions opts{};
        opts.texture_resolution = 256U;
        nane::CharacterCookReport report{};
        std::string err;
        NANE_EXPECT(nane::cook_character_package_to_project(cook_pkg, tmp.dir, opts, report, err),
                   err);

        const std::filesystem::path asset_root = tmp.dir / "assets";
        const std::filesystem::path mat_dir =
            asset_root / "characters" / report.character_slug / "materials";
        for (const char* slot : {"outfit_primary", "outfit_secondary"}) {
            const std::filesystem::path mat_path =
                mat_dir / (std::string(slot) + ".nanematerial.json");
            std::string mat_bytes;
            NANE_EXPECT(read_file_bytes(mat_path, mat_bytes),
                       std::string("Missing cooked material JSON: ") + slot);
            const Json mat_json = Json::parse(mat_bytes, nullptr, false);
            NANE_EXPECT(!mat_json.is_discarded(),
                       std::string("Invalid cooked material JSON: ") + slot);
            NANE_EXPECT(mat_json.value("occlusion_in_metallic_roughness", false),
                       std::string(slot) + ": occlusion_in_metallic_roughness must be true");
            NANE_EXPECT(mat_json.value("double_sided", false),
                       std::string(slot) + ": double_sided must be true");
            NANE_EXPECT(mat_json.contains("pbr") && mat_json["pbr"].is_object(),
                       std::string(slot) + ": missing pbr object");
            const float j_met = mat_json["pbr"].value("metallic", -1.0F);
            const float j_rgh = mat_json["pbr"].value("roughness", -1.0F);
            NANE_EXPECT(std::abs(j_met - 1.0F) < 1.0e-5F &&
                       std::abs(j_rgh - 1.0F) < 1.0e-5F,
                       std::string(slot) + ": JSON pbr metallic/roughness factors must be 1.0");
        }

        const auto reloaded = nane::load_cooked_model_asset(asset_root, report.model_asset_relative);
        NANE_EXPECT(static_cast<bool>(reloaded), reloaded.error().message);
        for (const char* slot : {"outfit_primary", "outfit_secondary"}) {
            const nane::CookedModelMaterial* found = nullptr;
            for (const auto& mat : reloaded.value().materials) {
                if (mat.name == slot) {
                    found = &mat;
                    break;
                }
            }
            NANE_EXPECT(found != nullptr, std::string("Reloaded model missing material ") + slot);
            NANE_EXPECT((found->coverage & nane::material_coverage_packed_ao_bit) != 0U,
                       std::string(slot) + ": packed AO bit missing on reloaded material");
            NANE_EXPECT((found->coverage & nane::material_coverage_two_sided_bit) != 0U,
                       std::string(slot) + ": double_sided bit missing on reloaded material");
            NANE_EXPECT(std::abs(found->factors.metallic - 1.0F) < 1.0e-5F &&
                       std::abs(found->factors.roughness - 1.0F) < 1.0e-5F,
                       std::string(slot) + ": Reloaded PBR factors metallic/roughness must be 1.0");
        }
    }

    // 7. Baked PBR texture validation at 256 resolution.
    constexpr std::uint32_t bake_res = 256U;
    {
        // 7a. brushed_steel primary (> 0.70 metalness) vs cloth_linen / denim (< 0.10 median).
        nane::CharacterPackage steel_pkg = nane::make_default_character_package(
            "pbr_steel", "PBR Steel");
        steel_pkg.wardrobe.top_style = nane::TopGarmentStyle::armor_cuirass;
        steel_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::tactical_greaves;
        steel_pkg.wardrobe.footwear_style = nane::FootwearStyle::greave_boots;
        steel_pkg.wardrobe.primary_material = nane::OutfitMaterialPreset::brushed_steel;
        steel_pkg.wardrobe.primary_color = {0.56F, 0.59F, 0.63F};
        const auto steel_mesh = nane::build_character_mesh(steel_pkg);
        const auto steel_tex = nane::bake_character_textures(steel_pkg, steel_mesh, bake_res);
        const auto* steel_sub = find_submesh_by_name(steel_mesh, "outfit_primary");
        const auto* steel_bt = find_baked_texture_by_slot(steel_tex, "outfit_primary");
        NANE_EXPECT(steel_sub != nullptr && steel_bt != nullptr,
                   "Missing outfit_primary submesh or texture for brushed_steel");
        NANE_EXPECT(steel_bt->width == bake_res && steel_bt->height == bake_res &&
                   steel_bt->metallic_roughness_rgba.size() ==
                       static_cast<std::size_t>(bake_res) * bake_res * 4U,
                   "Unexpected baked texture dimensions for brushed_steel");

        const auto steel_cov = rasterize_submesh_coverage(steel_mesh, *steel_sub, bake_res);
        std::vector<float> steel_metals;
        double steel_metal_sum = 0.0;
        for (std::size_t px = 0U; px < steel_cov.size(); ++px) {
            if (!steel_cov[px].covered || steel_cov[px].zone !=
                static_cast<std::uint8_t>(nane::GarmentZoneId::armor_plate)) {
                continue;
            }
            const float m = static_cast<float>(steel_bt->metallic_roughness_rgba[px * 4U + 2U]) / 255.0F;
            steel_metals.push_back(m);
            steel_metal_sum += static_cast<double>(m);
        }
        NANE_EXPECT(!steel_metals.empty(), "brushed_steel must cover UV pixels");
        const float steel_mean_m = static_cast<float>(
            steel_metal_sum / static_cast<double>(steel_metals.size()));
        const std::size_t steel_mid = steel_metals.size() / 2U;
        std::nth_element(
            steel_metals.begin(),
            steel_metals.begin() + static_cast<std::ptrdiff_t>(steel_mid),
            steel_metals.end());
        const float steel_median_m = steel_metals[steel_mid];
        NANE_EXPECT(steel_mean_m > 0.70F && steel_median_m > 0.70F,
                   "brushed_steel primary ORM metalness must exceed 0.70 (mean=" +
                   std::to_string(steel_mean_m) + ", median=" +
                   std::to_string(steel_median_m) + ")");

        for (const nane::OutfitMaterialPreset cloth_preset :
             {nane::OutfitMaterialPreset::cloth_linen, nane::OutfitMaterialPreset::denim,
              nane::OutfitMaterialPreset::tactical_weave}) {
            nane::CharacterPackage cloth_pkg = nane::make_default_character_package(
                "pbr_cloth", "PBR Cloth");
            cloth_pkg.wardrobe.top_style = nane::TopGarmentStyle::hoodie;
            cloth_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::trousers;
            cloth_pkg.wardrobe.primary_material = cloth_preset;
            const auto cloth_mesh = nane::build_character_mesh(cloth_pkg);
            const auto cloth_tex = nane::bake_character_textures(cloth_pkg, cloth_mesh, bake_res);
            const auto* cloth_sub = find_submesh_by_name(cloth_mesh, "outfit_primary");
            const auto* cloth_bt = find_baked_texture_by_slot(cloth_tex, "outfit_primary");
            NANE_EXPECT(cloth_sub != nullptr && cloth_bt != nullptr,
                       "Missing outfit_primary submesh or texture for dielectric fabric");
            const auto cloth_cov = rasterize_submesh_coverage(cloth_mesh, *cloth_sub, bake_res);
            std::vector<float> cloth_metals;
            std::size_t matte_panel_texels = 0U;
            std::size_t panel_texels = 0U;
            for (std::size_t px = 0U; px < cloth_cov.size(); ++px) {
                if (!cloth_cov[px].covered) {
                    continue;
                }
                cloth_metals.push_back(
                    static_cast<float>(cloth_bt->metallic_roughness_rgba[px * 4U + 2U]) / 255.0F);
                const auto zone = static_cast<nane::GarmentZoneId>(cloth_cov[px].zone);
                if (zone == nane::GarmentZoneId::torso_main || zone == nane::GarmentZoneId::sleeve_main) {
                    ++panel_texels;
                    if (cloth_bt->metallic_roughness_rgba[px * 4U + 1U] >= 204U) ++matte_panel_texels;
                }
            }
            NANE_EXPECT(!cloth_metals.empty(), "Dielectric fabric must cover UV pixels");
            NANE_EXPECT(panel_texels > 0U && matte_panel_texels >= panel_texels * 0.95,
                       std::string(nane::to_token(cloth_preset)) +
                       " unpainted torso and sleeves must have broad, matte highlights");
            const std::size_t mid = cloth_metals.size() / 2U;
            std::nth_element(
                cloth_metals.begin(),
                cloth_metals.begin() + static_cast<std::ptrdiff_t>(mid),
                cloth_metals.end());
            NANE_EXPECT(cloth_metals[mid] < 0.10F,
                       std::string(nane::to_token(cloth_preset)) +
                       " median ORM metalness must be < 0.10 (got " +
                       std::to_string(cloth_metals[mid]) + ")");
        }

        // 7b & 7c. leather secondary with has_belt=true: dielectric straps AND metallic buckle in
        //          the same ORM texture, plus AO variation and normal perturbation.
        nane::CharacterPackage belt_pkg = nane::make_default_character_package(
            "pbr_belt", "PBR Belt");
        belt_pkg.wardrobe.top_style = nane::TopGarmentStyle::trench_coat;
        belt_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::cargo_pants;
        belt_pkg.wardrobe.footwear_style = nane::FootwearStyle::combat_boots;
        belt_pkg.wardrobe.primary_material = nane::OutfitMaterialPreset::leather;
        belt_pkg.wardrobe.secondary_material = nane::OutfitMaterialPreset::leather;
        belt_pkg.wardrobe.accent_color = {0.84F, 0.65F, 0.28F};
        belt_pkg.wardrobe.has_belt = true;
        belt_pkg.wardrobe.has_gloves = true;
        belt_pkg.wardrobe.wear_and_tear = 0.40F;

        const auto belt_mesh = nane::build_character_mesh(belt_pkg);
        const auto belt_tex = nane::bake_character_textures(belt_pkg, belt_mesh, bake_res);
        const auto* sec_sub = find_submesh_by_name(belt_mesh, "outfit_secondary");
        const auto* sec_bt = find_baked_texture_by_slot(belt_tex, "outfit_secondary");
        const auto* prim_sub = find_submesh_by_name(belt_mesh, "outfit_primary");
        const auto* prim_bt = find_baked_texture_by_slot(belt_tex, "outfit_primary");
        NANE_EXPECT(sec_sub != nullptr && sec_bt != nullptr &&
                   prim_sub != nullptr && prim_bt != nullptr,
                   "Missing submeshes or baked textures for leather+belt check");

        const auto sec_cov = rasterize_submesh_coverage(belt_mesh, *sec_sub, bake_res);
        std::size_t strap_dielectric_px = 0U;
        std::size_t buckle_metallic_px = 0U;
        std::uint8_t min_ao = 255U;
        std::uint8_t max_ao = 0U;
        std::uint8_t min_nx = 255U;
        std::uint8_t max_nx = 0U;
        std::uint8_t min_ny = 255U;
        std::uint8_t max_ny = 0U;

        for (std::size_t px = 0U; px < sec_cov.size(); ++px) {
            if (!sec_cov[px].covered) {
                continue;
            }
            const std::size_t off = px * 4U;
            const std::uint8_t ao_b = sec_bt->metallic_roughness_rgba[off + 0U];
            const float metal = static_cast<float>(sec_bt->metallic_roughness_rgba[off + 2U]) / 255.0F;
            min_ao = (std::min)(min_ao, ao_b);
            max_ao = (std::max)(max_ao, ao_b);
            min_nx = (std::min)(min_nx, sec_bt->normal_rgba[off + 0U]);
            max_nx = (std::max)(max_nx, sec_bt->normal_rgba[off + 0U]);
            min_ny = (std::min)(min_ny, sec_bt->normal_rgba[off + 1U]);
            max_ny = (std::max)(max_ny, sec_bt->normal_rgba[off + 1U]);

            const auto z = static_cast<nane::GarmentZoneId>(sec_cov[px].zone);
            if (z == nane::GarmentZoneId::belt_strap && metal < 0.15F) {
                ++strap_dielectric_px;
            } else if (z == nane::GarmentZoneId::belt_buckle && metal > 0.75F) {
                ++buckle_metallic_px;
            }
        }
        NANE_EXPECT(strap_dielectric_px >= 20U,
                   "Leather belt strap must produce dielectric ORM metalness < 0.15 pixels (got " +
                   std::to_string(strap_dielectric_px) + ")");
        NANE_EXPECT(buckle_metallic_px >= 8U,
                   "Belt buckle must produce metallic ORM metalness > 0.75 pixels (got " +
                   std::to_string(buckle_metallic_px) + ")");
        NANE_EXPECT(static_cast<int>(min_ao) < static_cast<int>(max_ao) - 20,
                   "Baked ORM AO (R channel) must vary across cavities (min=" +
                   std::to_string(min_ao) + ", max=" + std::to_string(max_ao) + ")");
        NANE_EXPECT((max_nx - min_nx) >= 8U || (max_ny - min_ny) >= 8U,
                   "Baked normal map must exhibit real micro-surface perturbation");

        // Also verify primary slot AO & normal variation
        const auto prim_cov = rasterize_submesh_coverage(belt_mesh, *prim_sub, bake_res);
        std::uint8_t p_min_ao = 255U;
        std::uint8_t p_max_ao = 0U;
        std::uint8_t p_min_nx = 255U;
        std::uint8_t p_max_nx = 0U;
        std::uint8_t p_min_ny = 255U;
        std::uint8_t p_max_ny = 0U;
        for (std::size_t px = 0U; px < prim_cov.size(); ++px) {
            if (!prim_cov[px].covered) {
                continue;
            }
            const std::size_t off = px * 4U;
            p_min_ao = (std::min)(p_min_ao, prim_bt->metallic_roughness_rgba[off + 0U]);
            p_max_ao = (std::max)(p_max_ao, prim_bt->metallic_roughness_rgba[off + 0U]);
            p_min_nx = (std::min)(p_min_nx, prim_bt->normal_rgba[off + 0U]);
            p_max_nx = (std::max)(p_max_nx, prim_bt->normal_rgba[off + 0U]);
            p_min_ny = (std::min)(p_min_ny, prim_bt->normal_rgba[off + 1U]);
            p_max_ny = (std::max)(p_max_ny, prim_bt->normal_rgba[off + 1U]);
        }
        NANE_EXPECT(static_cast<int>(p_min_ao) < static_cast<int>(p_max_ao) - 20,
                   "Primary ORM AO (R channel) must vary across garment cavities");
        NANE_EXPECT((p_max_nx - p_min_nx) >= 8U || (p_max_ny - p_min_ny) >= 8U,
                   "Primary normal map must exhibit real micro-surface perturbation");

        // 7d. wear_and_tear = 0.75F vs 0.0F measurably changes baked albedo & roughness.
        nane::CharacterPackage clean_pkg = nane::make_default_character_package(
            "pbr_wear", "PBR Wear");
        clean_pkg.wardrobe.top_style = nane::TopGarmentStyle::jacket;
        clean_pkg.wardrobe.bottom_style = nane::BottomGarmentStyle::trousers;
        clean_pkg.wardrobe.footwear_style = nane::FootwearStyle::boots;
        clean_pkg.wardrobe.primary_material = nane::OutfitMaterialPreset::leather;
        clean_pkg.wardrobe.secondary_material = nane::OutfitMaterialPreset::denim;
        clean_pkg.wardrobe.primary_color = {0.22F, 0.15F, 0.11F};
        clean_pkg.wardrobe.secondary_color = {0.18F, 0.27F, 0.40F};
        clean_pkg.wardrobe.has_belt = true;
        clean_pkg.wardrobe.wear_and_tear = 0.0F;

        nane::CharacterPackage worn_pkg = clean_pkg;
        worn_pkg.wardrobe.wear_and_tear = 0.75F;

        const auto wear_mesh = nane::build_character_mesh(clean_pkg);
        const auto clean_tex = nane::bake_character_textures(clean_pkg, wear_mesh, bake_res);
        const auto worn_tex = nane::bake_character_textures(worn_pkg, wear_mesh, bake_res);

        for (const char* slot : {"outfit_primary", "outfit_secondary"}) {
            const auto* w_sub = find_submesh_by_name(wear_mesh, slot);
            const auto* bt_clean = find_baked_texture_by_slot(clean_tex, slot);
            const auto* bt_worn = find_baked_texture_by_slot(worn_tex, slot);
            NANE_EXPECT(w_sub != nullptr && bt_clean != nullptr && bt_worn != nullptr,
                       std::string("Missing submesh/texture for wear test: ") + slot);
            const auto w_cov = rasterize_submesh_coverage(wear_mesh, *w_sub, bake_res);
            double sum_albedo_diff = 0.0;
            double sum_rough_diff = 0.0;
            std::size_t cov_count = 0U;
            for (std::size_t px = 0U; px < w_cov.size(); ++px) {
                if (!w_cov[px].covered) {
                    continue;
                }
                const std::size_t off = px * 4U;
                const int dr = std::abs(
                    static_cast<int>(bt_worn->base_color_rgba[off + 0U]) -
                    static_cast<int>(bt_clean->base_color_rgba[off + 0U]));
                const int dg = std::abs(
                    static_cast<int>(bt_worn->base_color_rgba[off + 1U]) -
                    static_cast<int>(bt_clean->base_color_rgba[off + 1U]));
                const int db = std::abs(
                    static_cast<int>(bt_worn->base_color_rgba[off + 2U]) -
                    static_cast<int>(bt_clean->base_color_rgba[off + 2U]));
                const int drgh = std::abs(
                    static_cast<int>(bt_worn->metallic_roughness_rgba[off + 1U]) -
                    static_cast<int>(bt_clean->metallic_roughness_rgba[off + 1U]));
                sum_albedo_diff += static_cast<double>(dr + dg + db) / 3.0;
                sum_rough_diff += static_cast<double>(drgh);
                ++cov_count;
            }
            NANE_EXPECT(cov_count > 0U, std::string("No covered pixels for ") + slot);
            const double mean_albedo_diff = sum_albedo_diff / static_cast<double>(cov_count);
            const double mean_rough_diff = sum_rough_diff / static_cast<double>(cov_count);
            NANE_EXPECT(mean_albedo_diff > 0.15 && mean_rough_diff > 0.10,
                       std::string(slot) + ": wear_and_tear=0.75 vs 0.0 must measurably change "
                       "albedo (diff=" + std::to_string(mean_albedo_diff) +
                       ") and roughness (diff=" + std::to_string(mean_rough_diff) + ")");
        }
    }

    return true;
}

} // namespace

int main() {
    if (!test_studio_stage_assets()) return 12;
    if (!test_base_library_and_detail_tiers()) return 11;
    if (!test_randomize_character_appearance()) return 1;
    if (!test_skin_paint_across_uv_seams()) return 1;
    if (!test_animated_surface_picker()) return 1;
    if (!test_scalp_attachment_and_exposed_skin()) return 10;
    if (!test_optional_hair_motion()) return 1;
    if (!test_groom_root_masks_controls_and_region_stability()) {
        return 10;
    }
    if (!test_non_destructive_handoff_and_foreign_fields()) {
        return 1;
    }
    if (!test_50_bone_mesh_sculpt_paint_raycast_and_occlusion()) {
        return 2;
    }
    if (!test_clips_facial_rig_and_bilingual_voice_synth()) {
        return 3;
    }
    try {
        if (!test_offline_ai_and_full_cook_roundtrip()) return 4;
    } catch (const std::exception& e) {
        std::cerr << "Studio publication failed: " << e.what() << '\n';
        return 4;
    }
    if (!test_female_and_male_templates_morphs_and_ai()) {
        return 5;
    }
    if (!test_production_skin_eyes_and_strand_groom()) {
        return 6;
    }
    if (!test_unified_character_studio_cli_discover_and_verify()) {
        return 7;
    }
    if (!test_anatomical_rig_and_human_locomotion_biomechanics()) {
        return 8;
    }
    if (!test_production_wardrobe_geometry_materials_and_uv_isolation()) {
        return 9;
    }
    std::cout << "[PASS] nane_character_suite_tests passed all checks.\n";
    return 0;
}
