#include "character_studio_shell.hpp"
#include "studio_grid.hpp"
#include "studio_widgets.hpp"

#include "icon_system.hpp"
#include "png_encoder.hpp"
#include "runtime_assets.hpp"
#include "fatal.hpp"
#include "window_icon_sdl.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commdlg.h>
#endif

namespace nane {
namespace {

using Json = nlohmann::json;

[[nodiscard]] std::string ascii_lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

void copy_cstr(char* dst, const std::size_t dst_size, const std::string_view src) noexcept {
    if (dst == nullptr || dst_size == 0U) {
        return;
    }
    const std::size_t n = std::min(src.size(), dst_size - 1U);
    if (n > 0U) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

[[nodiscard]] std::optional<float> parse_finite_float(const std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    const std::string copy(text);
    char* end_ptr = nullptr;
    const float value = std::strtof(copy.c_str(), &end_ptr);
    if (end_ptr == nullptr || end_ptr == copy.c_str()) {
        return std::nullopt;
    }
    while (*end_ptr != '\0' && std::isspace(static_cast<unsigned char>(*end_ptr)) != 0) {
        ++end_ptr;
    }
    if (*end_ptr != '\0' || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] std::optional<glm::vec3> parse_hex_rgb(std::string_view hex) noexcept {
    if (hex.starts_with('#')) {
        hex.remove_prefix(1U);
    }
    if (hex.size() != 6U) {
        return std::nullopt;
    }
    const auto nibble = [](const char c) noexcept -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return 10 + (c - 'a');
        }
        if (c >= 'A' && c <= 'F') {
            return 10 + (c - 'A');
        }
        return -1;
    };
    std::array<float, 3U> out{};
    for (std::size_t i = 0U; i < 3U; ++i) {
        const int hi = nibble(hex[i * 2U]);
        const int lo = nibble(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<float>((hi << 4) | lo) / 255.0F;
    }
    return glm::vec3(out[0], out[1], out[2]);
}

[[nodiscard]] std::optional<FootwearStyle> parse_preview_footwear_style(
    const std::string_view token) {
    const std::string low = ascii_lower(token);
    if (const auto exact = parse_footwear_style(low)) {
        return exact;
    }
    if (low == "shoes" || low == "low_shoes") {
        return FootwearStyle::sneakers;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<HairStyle> parse_preview_hair_style(
    const std::string_view token) {
    const std::string low = ascii_lower(token);
    if (const auto exact = parse_hair_style(low)) {
        return exact;
    }
    if (low == "short_tousled" || low == "tousled") {
        return HairStyle::short_crop;
    }
    if (low == "long_wavy" || low == "wavy") {
        return HairStyle::bob;
    }
    if (low == "braided_crown" || low == "braided") {
        return HairStyle::ponytail;
    }
    return std::nullopt;
}

void apply_cli_preview_overrides(
    const CharacterStudioCliArgs& args,
    CharacterPackage& pkg) {
    if (const auto v = args.find_option("base-model")) pkg.body.base_model = *parse_character_base_model(*v);
    if (const auto v = args.find_option("detail-tier")) pkg.body.detail_tier = *parse_character_detail_tier(*v);
    if (const auto v = args.find_option("top")) {
        if (const auto s = parse_top_garment_style(ascii_lower(*v))) {
            pkg.wardrobe.top_style = *s;
        }
    }
    if (const auto v = args.find_option("bottom")) {
        if (const auto s = parse_bottom_garment_style(ascii_lower(*v))) {
            pkg.wardrobe.bottom_style = *s;
        }
    }
    if (const auto v = args.find_option("footwear")) {
        if (const auto s = parse_preview_footwear_style(*v)) {
            pkg.wardrobe.footwear_style = *s;
        }
    }
    if (const auto v = args.find_option("hair")) {
        if (const auto s = parse_preview_hair_style(*v)) {
            pkg.wardrobe.hair_style = *s;
        }
    }
    if (args.has_flag("hair-physics") || args.has_flag("no-hair-physics"))
        pkg.wardrobe.groom.physics = !args.has_flag("no-hair-physics");
    if (const auto v = args.find_option("hair-density")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.density = *value;
        }
    }
    if (const auto v = args.find_option("hair-length")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.length = *value;
        }
    }
    if (const auto v = args.find_option("hair-width")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.width = *value;
        }
    }
    if (const auto v = args.find_option("hair-clumping")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.clumping = *value;
        }
    }
    if (const auto v = args.find_option("hair-flyaways")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.flyaways = *value;
        }
    }
    if (const auto v = args.find_option("hair-tip-color")) {
        if (const auto value = parse_hex_rgb(*v)) {
            pkg.wardrobe.groom.tip_color_srgb = *value;
        }
    }
    if (const auto v = args.find_option("hair-tip-dye")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.tip_dye_strength = *value;
        }
    }
    if (const auto v = args.find_option("hair-tip-start")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.tip_dye_start = *value;
        }
    }
    if (const auto v = args.find_option("hair-part")) {
        if (const auto value = parse_finite_float(*v)) {
            pkg.wardrobe.groom.part = *value;
        }
    }
    if (args.has_flag("no-hood")) {
        if (pkg.wardrobe.hair_style == HairStyle::hood) {
            pkg.wardrobe.hair_style = (pkg.body.gender == CharacterGender::female)
                ? HairStyle::bob
                : HairStyle::short_crop;
        }
    } else if (args.has_flag("hood")) {
        pkg.wardrobe.hair_style = HairStyle::hood;
    }
    if (const auto v = args.find_option("material")) {
        if (const auto m = parse_outfit_material_preset(ascii_lower(*v))) {
            pkg.wardrobe.primary_material = *m;
        }
    }
    if (const auto v = args.find_option("secondary-material")) {
        if (const auto m = parse_outfit_material_preset(ascii_lower(*v))) {
            pkg.wardrobe.secondary_material = *m;
        }
    }
    if (const auto v = args.find_option("primary-color")) {
        if (const auto rgb = parse_hex_rgb(*v)) {
            pkg.wardrobe.primary_color = *rgb;
        }
    }
    if (const auto v = args.find_option("secondary-color")) {
        if (const auto rgb = parse_hex_rgb(*v)) {
            pkg.wardrobe.secondary_color = *rgb;
        }
    }
    if (const auto v = args.find_option("accent-color")) {
        if (const auto rgb = parse_hex_rgb(*v)) {
            pkg.wardrobe.accent_color = *rgb;
        }
    }
    if (const auto v = args.find_option("footwear-color")) {
        if (const auto rgb = parse_hex_rgb(*v)) {
            pkg.wardrobe.footwear_color = *rgb;
        }
    }
    if (const auto v = args.find_option("hair-color")) {
        if (const auto rgb = parse_hex_rgb(*v)) {
            pkg.wardrobe.hair_color = *rgb;
        }
    }
    if (const auto v = args.find_option("wear")) {
        if (const auto wear = parse_finite_float(*v)) {
            pkg.wardrobe.wear_and_tear = std::clamp(*wear, 0.0F, 1.0F);
        }
    }
    if (args.has_flag("belt")) {
        pkg.wardrobe.has_belt = true;
    }
    if (args.has_flag("no-belt")) {
        pkg.wardrobe.has_belt = false;
    }
    if (args.has_flag("gloves")) {
        pkg.wardrobe.has_gloves = true;
    }
    if (args.has_flag("no-gloves")) {
        pkg.wardrobe.has_gloves = false;
    }
    if (args.has_flag("pauldrons")) {
        pkg.wardrobe.has_pauldrons = true;
    }
    if (args.has_flag("no-pauldrons")) {
        pkg.wardrobe.has_pauldrons = false;
    }
    if (args.has_flag("cape")) {
        pkg.wardrobe.has_cape = true;
    }
    if (args.has_flag("no-cape")) {
        pkg.wardrobe.has_cape = false;
    }
    if (args.has_flag("studio-underwear")) {
        pkg.wardrobe.studio_underwear = true;
    }
    if (args.has_flag("no-studio-underwear")) {
        pkg.wardrobe.studio_underwear = false;
    }
    if (args.has_flag("beard")) {
        pkg.wardrobe.has_beard = true;
    }
    if (args.has_flag("no-beard")) {
        pkg.wardrobe.has_beard = false;
    }
    if (args.has_flag("occlude-body")) {
        pkg.wardrobe.occlude_covered_body = true;
    }
    if (args.has_flag("no-occlude-body")) {
        pkg.wardrobe.occlude_covered_body = false;
    }
    sanitize_character_package(pkg);
}

[[nodiscard]] CharacterPackage make_studio_character_template(
    const std::string_view slug,
    const std::string_view display_name,
    const CharacterGender gender,
    const CharacterRole role) {
    const std::string clean_slug = sanitize_character_slug(slug);
    CharacterPackage pkg = make_default_character_package(
        clean_slug.empty() ? "hero" : clean_slug,
        display_name.empty() ? "New Character" : display_name);
    pkg.identity.role = role;
    pkg.body.gender = gender;
    if (gender == CharacterGender::female) {
        pkg.body.height_meters = 1.70F;
        pkg.body.shoulder_width = 0.44F;
        pkg.body.waist_width = 0.42F;
        pkg.body.hip_width = 0.54F;
        pkg.body.musculature = 0.34F;
        pkg.body.lip_tint = 0.52F;
        pkg.wardrobe.hair_style = HairStyle::bob;
        pkg.wardrobe.has_beard = false;
        pkg.voice.pitch_hz = 195.0F;
    } else {
        pkg.wardrobe.hair_style = HairStyle::short_crop;
    }
    sanitize_character_package(pkg);
    return pkg;
}

struct ViewportRay final {
    glm::vec3 origin{0.0F};
    glm::vec3 direction{0.0F, 0.0F, -1.0F};
};

[[nodiscard]] std::optional<ViewportRay> compute_viewport_ray(
    const ImVec2 mouse,
    const ImVec2 image_min,
    const ImVec2 image_max,
    const FlyCamera& camera,
    const float vertical_fov_degrees) noexcept {
    const float width = image_max.x - image_min.x;
    const float height = image_max.y - image_min.y;
    if (width <= 1.0F || height <= 1.0F ||
        mouse.x < image_min.x || mouse.x > image_max.x ||
        mouse.y < image_min.y || mouse.y > image_max.y) {
        return std::nullopt;
    }
    const float ndc_x = ((mouse.x - image_min.x) / width) * 2.0F - 1.0F;
    // ImGui Y is top-down while camera up is +Y.
    const float ndc_y = 1.0F - ((mouse.y - image_min.y) / height) * 2.0F;
    const float tan_half_fov = std::tan(glm::radians(vertical_fov_degrees) * 0.5F);
    const float aspect = width / height;
    const glm::vec3 dir = glm::normalize(
        camera.forward() +
        camera.right() * (ndc_x * aspect * tan_half_fov) +
        camera.up() * (ndc_y * tan_half_fov));
    return ViewportRay{camera.position(), dir};
}

[[nodiscard]] std::optional<ImVec2> project_world_to_screen(
    const glm::vec3& world_pos,
    const FlyCamera& camera,
    const float vertical_fov_degrees,
    const ImVec2 image_min,
    const ImVec2 image_max) noexcept {
    const float width = image_max.x - image_min.x;
    const float height = image_max.y - image_min.y;
    if (width <= 1.0F || height <= 1.0F) {
        return std::nullopt;
    }
    const glm::vec3 rel = world_pos - camera.position();
    const float depth = glm::dot(rel, camera.forward());
    if (depth <= 0.05F) {
        return std::nullopt;
    }
    const float tan_half_fov = std::tan(glm::radians(vertical_fov_degrees) * 0.5F);
    const float aspect = width / height;
    const float ndc_x = glm::dot(rel, camera.right()) / (depth * aspect * tan_half_fov);
    const float ndc_y = glm::dot(rel, camera.up()) / (depth * tan_half_fov);
    if (std::abs(ndc_x) > 1.25F || std::abs(ndc_y) > 1.25F) {
        return std::nullopt;
    }
    const float sx = image_min.x + (ndc_x * 0.5F + 0.5F) * width;
    const float sy = image_min.y + (0.5F - ndc_y * 0.5F) * height;
    return ImVec2{sx, sy};
}

[[nodiscard]] std::filesystem::path resolve_default_project_directory(
    const std::filesystem::path& explicit_dir) {
    if (!explicit_dir.empty()) {
        std::error_code ec;
        const std::filesystem::path abs = std::filesystem::weakly_canonical(explicit_dir, ec);
        return ec ? explicit_dir : abs;
    }
    if (const char* documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS)) {
        const std::string_view utf8(documents);
        const auto workspace = std::filesystem::path(std::u8string(utf8.begin(), utf8.end())) / "nane" / "Character Studio";
        std::error_code ec;
        std::filesystem::create_directories(workspace / "characters", ec);
        if (ec) throw std::filesystem::filesystem_error("Create character workspace", workspace, ec);
        if (const auto bin = executable_directory()) {
            const auto examples = *bin / "character_studio" / "examples" / "characters";
            if (std::filesystem::is_directory(examples)) {
                for (const auto& example : discover_project_character_packages(examples.parent_path())) {
                    if (!trashed_package(workspace,example.filename()))
                        std::filesystem::copy_file(example,workspace/"characters"/example.filename(),
                                                   std::filesystem::copy_options::skip_existing);
                }
            }
        }
        return workspace;
    }
    return std::filesystem::current_path();
}

[[nodiscard]] std::filesystem::path character_by_slug(
    const std::filesystem::path& project, std::string_view name) {
    const auto slug=sanitize_character_slug(name);
    const auto package=default_character_package_path(project,slug);
    if (!binary_store(project) || std::filesystem::is_regular_file(package)) return package;
    const auto entry="characters/"+slug+"/"+slug+".naneasset.json";
    const auto model=project/"assets"/entry;
    if (std::filesystem::is_regular_file(project/"art/studio/characters"/(slug+".nanestudio")) ||
        std::filesystem::is_regular_file(model)) return model;
    // A catalog switch can precede the first archive rename. Resolve through
    // the same logical path as a direct open so recovery runs before preview.
    const auto view=binary_view(project/"assets");
    return view && view->lookup(entry) ? model : package;
}

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path) {
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

void write_mcp_response(const Json& response) {
    const std::string line = response.dump();
    std::fwrite(line.data(), 1U, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

[[nodiscard]] Json character_summary_json(
    const CharacterPackage& pkg,
    const std::filesystem::path& char_path,
    const std::filesystem::path& project_dir,
    const CharacterMeshBuildResult& mesh,
    const CharacterStudioWorkspace workspace,
    const bool last_cook_verified) {
    Json clip_names = Json::array();
    clip_names.push_back("idle");
    clip_names.push_back("walk");
    clip_names.push_back("run");
    clip_names.push_back("talk");
    return Json{
        {"slug", pkg.identity.slug},
        {"display_name", pkg.identity.display_name},
        {"role", std::string(to_token(pkg.identity.role))},
        {"gender", std::string(to_token(pkg.body.gender))},
        {"base_model", to_token(pkg.body.base_model)},
        {"detail_tier", to_token(pkg.body.detail_tier)},
        {"archetype", std::string(to_token(pkg.body.archetype))},
        {"height_meters", pkg.body.height_meters},
        {"sculpt_strokes", pkg.sculpt_strokes.size()},
        {"paint_strokes", pkg.paint_strokes.size()},
        {"dialogue_nodes", pkg.dialogue.nodes.size()},
        {"top_style", std::string(to_token(pkg.wardrobe.top_style))},
        {"bottom_style", std::string(to_token(pkg.wardrobe.bottom_style))},
        {"footwear_style", std::string(to_token(pkg.wardrobe.footwear_style))},
        {"hair_style", std::string(to_token(pkg.wardrobe.hair_style))},
        {"vertex_count", mesh.vertices.size()},
        {"triangle_count", mesh.indices.size() / 3U},
        {"bone_count", mesh.skeleton.bones.size()},
        {"submesh_count", mesh.submeshes.size()},
        {"workspace", std::string(to_token(workspace))},
        {"last_cook_verified", last_cook_verified},
        {"character_path", path_utf8(char_path)},
        {"project_directory", path_utf8(project_dir)},
        {"default_clips", clip_names},
    };
}

} // namespace

std::string_view to_token(const CharacterStudioWorkspace workspace) noexcept {
    switch (workspace) {
    case CharacterStudioWorkspace::anatomy_groom:
        return "gen";
    case CharacterStudioWorkspace::wardrobe_paint:
        return "outfit";
    case CharacterStudioWorkspace::acting_dialogue:
        return "act";
    case CharacterStudioWorkspace::cook_export:
        return "cook";
    }
    return "gen";
}

std::optional<CharacterStudioWorkspace> parse_character_studio_workspace(
    const std::string_view token) noexcept {
    const std::string lower = ascii_lower(token);
    if (lower == "gen" || lower == "anatomy" || lower == "1") {
        return CharacterStudioWorkspace::anatomy_groom;
    }
    if (lower == "outfit" || lower == "wardrobe" || lower == "paint" || lower == "2") {
        return CharacterStudioWorkspace::wardrobe_paint;
    }
    if (lower == "act" || lower == "acting" || lower == "dialogue" || lower == "3") {
        return CharacterStudioWorkspace::acting_dialogue;
    }
    if (lower == "cook" || lower == "export" || lower == "verify" || lower == "4") {
        return CharacterStudioWorkspace::cook_export;
    }
    return std::nullopt;
}

bool CharacterStudioShell::ScopedTempPreviewDir::create(
    std::string_view prefix,
    std::string& error) {
    reset();
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
    if (ec || base.empty()) {
        error = "Failed to locate system temp directory for studio preview.";
        return false;
    }
    const std::uint64_t stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    dir = base / (std::string(prefix) + "_" + std::to_string(stamp));
    std::filesystem::create_directories(dir / "assets", ec);
    if (ec) {
        error = "Failed to create temporary preview workspace: " + ec.message();
        dir.clear();
        return false;
    }
    return true;
}

void CharacterStudioShell::ScopedTempPreviewDir::reset() noexcept {
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        dir.clear();
    }
}

CharacterStudioShell::~CharacterStudioShell() {
    shutdown_gui();
}

bool CharacterStudioShell::parse_cli_args(
    int argc,
    char** argv,
    CharacterStudioCliArgs& out_args,
    std::string& out_error) {
    out_args = CharacterStudioCliArgs{};
    out_error.clear();

    const auto require_value = [&](int& idx, std::string_view flag) -> std::optional<std::string> {
        if (idx + 1 >= argc) {
            out_error = "Missing value after option " + std::string(flag);
            return std::nullopt;
        }
        ++idx;
        return std::string(argv[idx]);
    };

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i] != nullptr ? std::string_view(argv[i]) : std::string_view{};
        if (arg.empty()) {
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            out_args.help_requested = true;
            continue;
        }
        if (arg == "--cli") {
            out_args.cli_mode = true;
            continue;
        }
        if (arg == "--mcp-stdio") {
            out_args.mcp_stdio = true;
            continue;
        }
        if (arg == "--cook") {
            out_args.cook_after_cli = true;
            continue;
        }
        if (arg == "--validation") {
            out_args.validation = true;
            continue;
        }
        if (arg == "--no-validation") {
            out_args.validation = false;
            continue;
        }
        if (arg == "--offline") {
            out_args.ollama.enable_network = false;
            continue;
        }
        if (arg == "--focus-face") {
            out_args.focus_face = true;
            continue;
        }
        if (arg == "--hair-physics" || arg == "--no-hair-physics" ||
            arg == "--verify" || arg == "--dry-run" || arg == "--json" ||
            arg == "--no-voice" || arg == "--no-prefabs" || arg == "--no-loc" ||
            arg == "--cape" || arg == "--no-cape" ||
            arg == "--pauldrons" || arg == "--no-pauldrons" ||
            arg == "--gloves" || arg == "--no-gloves" ||
            arg == "--belt" || arg == "--no-belt" ||
            arg == "--beard" || arg == "--no-beard" ||
            arg == "--studio-underwear" || arg == "--no-studio-underwear" ||
            arg == "--hood" || arg == "--no-hood" ||
            arg == "--closeup" || arg == "--motion-matching" ||
            arg == "--occlude-body" || arg == "--no-occlude-body" ||
            arg == "--tailor" || arg == "--rig-overlay") {
            out_args.options[std::string(arg.substr(2U))] = "true";
            continue;
        }
        if (arg == "--tab" || arg == "--workspace") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            const auto parsed = parse_character_studio_workspace(*val);
            if (!parsed) {
                out_error = "Unknown workspace tab for " + std::string(arg) + ": " + *val;
                return false;
            }
            out_args.initial_workspace = *parsed;
            continue;
        }
        if (arg == "--screenshot") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            out_args.screenshot_path = std::filesystem::path(std::u8string(val->begin(),val->end()));
            continue;
        }
        if (arg == "--project") {
            out_args.open_project = true;
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            out_args.project_directory = std::filesystem::path(std::u8string(val->begin(), val->end()));
            continue;
        }
        if (arg == "--character" || arg == "--input") {
            out_args.explicit_character = true;
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            const std::filesystem::path p(std::u8string(val->begin(), val->end()));
            if (p.has_parent_path() || p.extension() == ".json") {
                out_args.character_path = p;
            } else {
                out_args.character_slug = sanitize_character_slug(*val);
            }
            continue;
        }
        if (arg == "--slug") {
            out_args.explicit_character = true;
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            out_args.character_slug = sanitize_character_slug(*val);
            continue;
        }
        if (arg == "--smoke-frames") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            try {
                out_args.smoke_frames = static_cast<std::uint32_t>(std::stoul(*val));
            } catch (...) {
                out_error = "Invalid integer for --smoke-frames: " + *val;
                return false;
            }
            continue;
        }
        if (arg == "--width") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            try {
                out_args.width = std::clamp(
                    static_cast<std::uint32_t>(std::stoul(*val)), 320U, 3840U);
            } catch (...) {
                out_error = "Invalid integer for --width: " + *val;
                return false;
            }
            continue;
        }
        if (arg == "--height") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            try {
                out_args.height = std::clamp(
                    static_cast<std::uint32_t>(std::stoul(*val)), 240U, 2160U);
            } catch (...) {
                out_error = "Invalid integer for --height: " + *val;
                return false;
            }
            continue;
        }
        if (arg == "--ollama-host") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            out_args.ollama.host = *val;
            continue;
        }
        if (arg == "--ollama-port") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            try {
                const unsigned long parsed = std::stoul(*val);
                if (parsed == 0UL || parsed > 65535UL) {
                    out_error = "Ollama port out of range: " + *val;
                    return false;
                }
                out_args.ollama.port = static_cast<std::uint16_t>(parsed);
            } catch (...) {
                out_error = "Invalid integer for --ollama-port: " + *val;
                return false;
            }
            continue;
        }
        if (arg == "--ollama-model") {
            const auto val = require_value(i, arg);
            if (!val) {
                return false;
            }
            out_args.ollama.model = *val;
            continue;
        }
        if (arg.starts_with("--")) {
            const std::size_t eq = arg.find('=');
            if (eq != std::string_view::npos) {
                const std::string key(arg.substr(2U, eq - 2U));
                const std::string val(arg.substr(eq + 1U));
                out_args.options[key] = val;
            } else {
                const std::string key(arg.substr(2U));
                if (i + 1 < argc && argv[i + 1] != nullptr &&
                    std::string_view(argv[i + 1]).starts_with("--") == false) {
                    ++i;
                    out_args.options[key] = argv[i];
                } else {
                    out_args.options[key] = "true";
                }
            }
            continue;
        }
        out_args.positional.emplace_back(arg);
    }

    if (const auto v = out_args.find_option("base-model"); v && !parse_character_base_model(*v)) {
        out_error = "Unknown base model: " + std::string(*v);
        return false;
    }
    if (const auto v = out_args.find_option("detail-tier"); v && !parse_character_detail_tier(*v)) {
        out_error = "Unknown detail tier: " + std::string(*v);
        return false;
    }
    if (out_args.character_path.empty() && !out_args.character_slug.empty()) {
        out_args.project_directory =
            resolve_default_project_directory(out_args.project_directory);
    } else if (out_args.project_directory.empty() && !out_args.character_path.empty()) {
        std::filesystem::path parent = std::filesystem::absolute(out_args.character_path).parent_path();
        if (out_args.character_path.extension()==".nanestudio" && parent.filename()=="characters" &&
            parent.parent_path().filename()=="studio" && parent.parent_path().parent_path().filename()=="art") {
            parent=parent.parent_path().parent_path().parent_path();
        } else if (ImportedCharacter::accepts(out_args.character_path)) {
            for (auto dir=parent;dir!=dir.root_path();dir=dir.parent_path()) {
                if (dir.filename()=="assets") { parent=dir.parent_path(); break; }
            }
        } else if (parent.filename() == "characters" && parent.has_parent_path()) {
            parent = parent.parent_path();
        }
        out_args.project_directory =
            resolve_default_project_directory(parent);
    }
    if (out_args.project_directory.empty()) {
        out_args.project_directory = resolve_default_project_directory({});
    }
    return true;
}

int CharacterStudioShell::run(
    int argc,
    char** argv,
    ICharacterStudioTool& tool) {
    CharacterStudioCliArgs args;
    std::string parse_error;
    if (!parse_cli_args(argc, argv, args, parse_error)) {
        std::cerr << tool.meta().cli_program_name << ": " << parse_error << "\n";
        return 2;
    }
    if (args.help_requested) {
        tool.print_cli_help();
        return 0;
    }
    if (dev_asset_path(args.project_directory) ||
        (!args.screenshot_path.empty() && dev_asset_path(args.screenshot_path))) {
        std::cerr << "Dev V2: pass --project <project-root> and keep exports outside assets/. Use save_character to publish.\n";
        return 2;
    }
    if (!args.has_flag("dry-run")) recover_dev_templates(args.project_directory);
    if (args.character_path.empty() && !args.character_slug.empty())
        args.character_path = args.explicit_character ?
            character_by_slug(args.project_directory,args.character_slug) :
            default_character_package_path(args.project_directory,args.character_slug);
    if (args.cli_mode || args.has_flag("dry-run")) {
        if (ImportedCharacter::accepts(args.character_path) || args.character_path.extension()==".nanestudio") {
            std::cerr << "Open the model or .nanestudio archive without --cli or --dry-run. Use --mcp-stdio and save_character to publish.\n";
            return 2;
        }
        return tool.run_cli(args);
    }

    if (args.mcp_stdio) original_stdout_buffer_ = std::ref(*std::cout.rdbuf(std::cerr.rdbuf()));
    initialize_gui(args, tool);

    auto prev_clock = std::chrono::steady_clock::now();
    last_metrics_update_ = prev_clock;

    while (running_) {
        auto frame_begin = std::chrono::steady_clock::now();
        const float dt_seconds = std::clamp(
            std::chrono::duration<float>(frame_begin - prev_clock).count(),
            0.0001F,
            0.1F);
        prev_clock = frame_begin;

        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            handle_sdl_event(event, tool);
        }
        if (!running_) {
            break;
        }

        const SDL_WindowFlags win_flags = SDL_GetWindowFlags(window_.get());
        int win_w = 0;
        int win_h = 0;
        SDL_GetWindowSizeInPixels(window_.get(), &win_w, &win_h);
        if ((win_flags & SDL_WINDOW_MINIMIZED) != 0U || win_w <= 0 || win_h <= 0) {
            // Only permitted sleep in AGENTS.md when 0x0 or minimized.
            SDL_Delay(16U);
            continue;
        }

        audio_.update(dt_seconds);
        if (active_speech_) {
            speech_elapsed_ += dt_seconds;
            if (speech_elapsed_ > active_speech_->duration_seconds + 0.08F) {
                active_speech_.reset();
                speech_elapsed_ = 0.0F;
                speech_voice_ = AudioVoiceHandle{};
            }
        }

        if (soma_) soma_->tick(*this,dt_seconds);
        else if (!preview_paused_) {
            preview_time_ += dt_seconds;
            if ((imported_ || !package_.gnm_head.empty() || motion_.page == StudioPanel::animations ||
                 preview_clip_name_.starts_with("Preview / ")) && !preview_matching_) {
                const auto it = std::ranges::find(preview_clips_, preview_clip_name_, &AnimationClip::name);
                if (it != preview_clips_.end() && it->duration_seconds > 0.F && preview_time_ > it->duration_seconds) {
                    preview_time_ = wrap_clip_time(preview_time_, it->duration_seconds, it->looping);
                    if (!it->looping) preview_paused_ = true;
                }
            }
        }

        poll_ai_completion(tool);
        motion_.poll(*this, tool);
        if (!imported_) tool.on_frame_tick(*this, dt_seconds);

        if (renderer_.poll_assets()) {
            submitted_scene_revision_ = 0U;
        }
        bool cooked_before_ui = false;
        if (preview_rebuild_requested_) {
            rebuild_preview_assets();
            preview_rebuild_requested_ = false;
            cooked_before_ui = true;
        } else if (!imported_) {
            cooked_before_ui = update_brush_preview();
        }
        if (cooked_before_ui) {
            renderer_.reset_metrics();
            ui_metrics_ = PerformanceSnapshot{};
            frame_begin = std::chrono::steady_clock::now();
            prev_clock = frame_begin;
        }

        if (stage_ready_ && !submitted_scene_revision_) {
            SceneTransform transform{};
            std::string error;
            if (!renderer_.prepare_editor_model(stage_dir_.dir, studio::stage_asset(show_grid_), transform, error)) {
                stage_ready_ = false;
                set_grid_visible(show_grid_);
                std::cerr << "Studio stage: " << error << '\n';
                set_status("Grid fallback: " + error, EditorTone::warning);
            }
        }
        const auto view = preview_scene_.build_render_view(
            scene_instances_, scene_models_, scene_lights_);
        if (view.revision != submitted_scene_revision_) {
            std::string scene_err;
            const auto asset_root = groom_review_ ? groom_review_->root :
                imported_ ? imported_->root : preview_temp_dir_.dir / "assets";
            const bool submitted = renderer_.update_editor_scene(view, asset_root, scene_err);
            // A resident studio floor alone does not make a character available for picking.
            preview_available_ = submitted && renderer_.inspect_rendered_node(preview_node_id_).has_model_draw;
            if (!submitted && !scene_err.empty()) {
                preview_error_ = scene_err;
                set_status("Preview scene load error: " + scene_err, EditorTone::danger);
            }
            submitted_scene_revision_ = view.revision;
        }

        if (groom_review_) {
            renderer_.set_skinned_model_pose(preview_node_id_,groom_review_->model,preview_pose_.active_skin_matrices());
        } else if (soma_) {
            sample_animation_clip(active_skeleton(),soma_->playing(),preview_time_,false,preview_pose_);
            compute_skinning_matrices(active_skeleton(),preview_pose_);
            soma_->track_camera(*this);
            renderer_.set_skinned_model_pose(preview_node_id_,preview_model_rel_,preview_pose_.active_skin_matrices());
        } else if (imported_) {
            sample_imported_pose();
        } else if (preview_node_id_ && !preview_mesh().skeleton.bones.empty()) {
            FacialPreviewParams effective_facial = preview_facial_;
            if (active_speech_) {
                const VisemeKeyframe vk = sample_viseme_track(
                    active_speech_->visemes, speech_elapsed_);
                effective_facial.jaw_open = std::max(effective_facial.jaw_open, vk.jaw_open);
                effective_facial.lip_round = std::max(effective_facial.lip_round, vk.lip_round);
                effective_facial.lip_wide = std::max(effective_facial.lip_wide, vk.lip_wide);
                effective_facial.upper_lip_raise =
                    std::max(effective_facial.upper_lip_raise, vk.upper_lip_raise);
            }
            if (bind_pose_override_) {
                set_bind_pose(preview_mesh().skeleton, preview_pose_);
                apply_facial_preview_pose(
                    preview_mesh().skeleton, effective_facial, preview_pose_);
                recompute_skeleton_pose_matrices(
                    preview_mesh().skeleton, preview_pose_);
            } else if (preview_matching_ && evaluate_motion_matching(
                    preview_mesh().skeleton, preview_clips_, motion_intent_,
                    preview_paused_ ? 0.0F : dt_seconds, true,
                    motion_player_, motion_scratch_, preview_pose_)) {
                apply_facial_preview_pose(preview_mesh().skeleton, effective_facial, preview_pose_);
            } else {
                evaluate_character_preview_pose(
                    preview_mesh().skeleton,
                    preview_clips_,
                    preview_clip_name_,
                    preview_time_,
                    effective_facial,
                    preview_pose_);
            }
            bool pinned = false;
            for (auto& control : package_.morph_controls) {
                if (control.bone >= preview_pose_.bone_count) continue;
                auto& x = preview_pose_.local[control.bone].translation.x;
                if (control.pinned) { x = control.value; pinned = true; }
                else control.value = std::clamp(x, -1.F, 1.F);
            }
            if (pinned) recompute_skeleton_pose_matrices(preview_mesh().skeleton, preview_pose_);
            if (bind_pose_override_) hair_motion_ = {};
            else if (package_.wardrobe.groom.physics) {
                hair_motion_.update(preview_mesh().skeleton, preview_pose_, preview_paused_ ? 0.F : dt_seconds);
            }
            renderer_.set_skinned_model_pose(
                preview_node_id_,
                preview_model_rel_,
                preview_pose_.active_skin_matrices());
        }

        synchronize_renderer_textures();
        if (render_gui_frame(tool, dt_seconds, frame_begin, cooked_before_ui)) {
            prev_clock = std::chrono::steady_clock::now();
        }
        ++rendered_frames_;
        if (groom_capture_.busy) advance_groom_capture();

        if (!screenshot_output_path_.empty()) {
            const std::size_t expected_textures = (imported_ ? 0U : preview_mesh().submeshes.size() * 3U) +
                (stage_ready_ ? 2U : 0U);
            const bool assets_ready =
                rendered_frames_ >= (imported_ ? 40U : 12U) &&
                preview_available_ &&
                renderer_.resident_editor_texture_count() >= expected_textures;
            if (!screenshot_requested_once_ && (assets_ready || rendered_frames_ >= 45U)) {
                screenshot_requested_once_ = renderer_.request_screenshot();
            }
            if (auto cap = renderer_.take_completed_screenshot()) {
                if (!*cap) {
                    std::cerr << "Screenshot capture failed: " << cap->error << "\n";
                    screenshot_failed_ = true;
                } else {
                    const PngEncodeResult png = encode_png_rgba(
                        cap->rgba, cap->width, cap->height);
                    if (!png) {
                        std::cerr << "Screenshot PNG encode failed: " << png.error << "\n";
                        screenshot_failed_ = true;
                    } else {
                        std::error_code ec;
                        const auto parent = screenshot_output_path_.parent_path();
                        if (!parent.empty()) {
                            std::filesystem::create_directories(parent, ec);
                        }
                        std::ofstream ofs(
                            screenshot_output_path_, std::ios::binary | std::ios::trunc);
                        if (!ofs.write(
                                reinterpret_cast<const char*>(png.bytes.data()),
                                static_cast<std::streamsize>(png.bytes.size()))) {
                            std::cerr << "Failed writing screenshot: "
                                      << screenshot_output_path_.string() << "\n";
                            screenshot_failed_ = true;
                        }
                    }
                }
                running_ = false;
            } else if (rendered_frames_ >= 90U) {
                std::cerr << "Timed out waiting for screenshot capture.\n";
                screenshot_failed_ = true;
                running_ = false;
            }
        }

        if (smoke_frames_remaining_ > 0U) {
            --smoke_frames_remaining_;
            if (smoke_frames_remaining_ == 0U) {
                running_ = false;
            }
        }
    }

    shutdown_gui();
    return screenshot_failed_ ? 1 : 0;
}

void CharacterStudioShell::initialize_gui(
    const CharacterStudioCliArgs& args,
    ICharacterStudioTool& tool) {
    project_directory_ = resolve_default_project_directory(args.project_directory);
    motion_.dev.initialize(project_directory_);
    character_path_ = args.character_path.empty()
        ? default_character_package_path(project_directory_, args.character_slug)
        : args.character_path;
    ollama_ = args.ollama;
    active_workspace_ = args.initial_workspace;
    window_title_base_ = std::string(tool.meta().window_title);
    smoke_frames_remaining_ = args.smoke_frames;
    screenshot_output_path_ = args.screenshot_path;
    screenshot_requested_once_ = false;
    screenshot_failed_ = false;
    rendered_frames_ = 0U;
    mcp_stdio_enabled_ = args.mcp_stdio;

    std::string err;
    if (dev_asset_path(character_path_) && !ImportedCharacter::accepts(character_path_))
        throw std::runtime_error("Dev V2 assets are virtual. Open the editable package under characters/ or use new_character.");
    if (!preview_temp_dir_.create(tool.meta().tool_id, err)) {
        throw std::runtime_error(err);
    }

    const bool browse = !args.explicit_character &&
        (args.open_project || trashed_package(project_directory_,character_path_.filename()));
    if (browse) {
        character_path_.clear();
        refresh_project_characters();
        if (!project_characters_.empty()) character_path_ = project_characters_.front().path;
    }
    if (ImportedCharacter::accepts(character_path_) || character_path_.extension()==".nanestudio") {
        if (!load_character_file(character_path_, tool, err)) throw std::runtime_error(err);
    } else if (browse && project_characters_.empty()) {
        package_ = make_default_character_package("new_character","New Character");
        open_new_char_modal_ = motion_.trash.empty();
        set_status(open_new_char_modal_ ? "Create your first character or import a Blender scene." :
                   "Create a character or restore one from Trash.",EditorTone::info);
    } else if (trashed_package(project_directory_,character_path_.filename()) && !std::filesystem::exists(character_path_)) {
        throw std::runtime_error("This character is in Trash. Open the project to restore it.");
    } else if (!load_or_create_character_package(
            character_path_, args.character_slug, package_, err)) {
        package_ = make_default_character_package(args.character_slug, args.character_slug);
        set_status("Created fresh character template: " + err, EditorTone::warning);
    } else {
        set_status("Loaded " + path_utf8(character_path_.filename()), EditorTone::success);
    }
    if (!imported_) apply_cli_preview_overrides(args, package_);
    last_cook_verified_ = false;
    refresh_project_characters();
    if (!imported_) {
        tool.on_package_loaded(package_);
        tool.on_workspace_changed(*this, active_workspace_);
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
    }
    sdl_initialized_ = true;

    const char* capture = SDL_getenv("NANE_OFFSCREEN_CAPTURE");
    const bool offscreen = capture && std::string_view(capture) == "1";
    window_.handle = SDL_CreateWindow(
        window_title_base_.c_str(),
        static_cast<int>(args.width),
        static_cast<int>(args.height),
        Renderer::window_flags() | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
            (offscreen ? SDL_WINDOW_HIDDEN : 0));
    if (window_.handle == nullptr) {
        throw std::runtime_error(std::string("SDL_CreateWindow failed: ") + SDL_GetError());
    }
    update_window_title();
    main_window_id_ = SDL_GetWindowID(window_.handle);
    // SDL on Windows uses the first icon group in this EXE, as does Explorer.
    // A bundled SDK can carry an older copy of the tool artwork.
#ifndef _WIN32
    apply_window_builtin_icon(window_.handle, BuiltinIconKind::character_studio);
#endif

    LightingSettings studio_lighting{};
    studio_lighting.dynamic = false;
    studio_lighting.voxel_gi = false;
    studio_lighting.cycle = false;
    studio_lighting.hour = 13.0;

    renderer_.initialize(
        window_.handle, args.validation,
        PresentPreference::immediate,
        RunMode::scene,
        1U,
        0U,
        AntiAliasingSettings{.method = AntiAliasingMethod::smaa, .smaa_quality = SmaaQuality::medium},
        !args.screenshot_path.empty() || args.mcp_stdio,
        true,
        true,
        studio_lighting,
        RenderFixture::none,
        ModelVertexFormat::automatic);
    static_cast<void>(renderer_.set_subsurface_mode(SubsurfaceMode::full_resolution));
    static_cast<void>(renderer_.set_tone_mapper(ToneMapper::gt7));
    ExposureSettings studio_exposure{};
    studio_exposure.mode = ExposureMode::fixed;
    studio_exposure.compensation_ev = 0.15F;
    static_cast<void>(renderer_.set_exposure_settings(studio_exposure));

    // Audio failure in headless/no-speaker test environments stays non-fatal.
    std::string audio_err;
    if (!audio_.initialize(AudioEngineOptions{}, audio_err)) {
        set_status("Audio initialized offline: " + audio_err, EditorTone::warning);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    imgui_initialized_ = true;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigDpiScaleFonts = true;

    ui_kit_.initialize(16.f);
    ui_kit_.set_compact(true);
    studio::apply_theme();
    SDL_SetWindowMinimumSize(window_.handle, 960, 640);

    if (!RenderGui::initialize_platform(window_.handle)) {
        throw std::runtime_error("ImGui_ImplSDL3_InitForVulkan failed.");
    }
    initialize_render_gui();
    static_cast<void>(renderer_.prepare_editor_viewport(RenderExtent{800U, 720U}));
    register_viewport_texture();

    // Pre-reserve steady-state scene build buffers (AGENTS.md Law 5).
    scene_instances_.reserve(16U);
    scene_models_.reserve(8U);
    scene_lights_.reserve(8U);

    // Keep the studio floor in the preview scene so the depth buffer masks it at the feet.
    preview_scene_ = SceneDocument{};
    stage_ready_ = stage_dir_.create("nane_studio_stage", err) && studio::write_stage(stage_dir_.dir, err);
    if (!stage_ready_) set_status("Grid fallback: " + err, EditorTone::warning);
    stage_id_ = preview_scene_.create_node("StudioStage", SceneNodeKind::model);
    if (auto n = preview_scene_.node(stage_id_)) {
        n->get().asset_path = studio::stage_asset(show_grid_);
        n->get().visible = stage_ready_;
    }
    floor_id_ = preview_scene_.create_node("StudioPlinth", SceneNodeKind::ground);
    if (auto n = preview_scene_.node(floor_id_)) {
        n->get().visible = !stage_ready_;
        n->get().transform.translation = glm::vec3(0.0F, -0.025F, 0.0F);
        n->get().transform.scale = glm::vec3(128.F, 0.05F, 128.F);
        n->get().material.base_color = glm::vec4(.25F, .25F, .25F, 1.0F);
        n->get().material.model = MaterialModel::prototype_grid;
        n->get().material.roughness = 0.72F;
        n->get().material.metallic = 0.08F;
    }
    studio_light_rig_ = preview_scene_.create_node("Portrait lights", SceneNodeKind::folder);
    const SceneNodeId key_id = preview_scene_.create_node("StudioKey", SceneNodeKind::point_light, studio_light_rig_);
    if (auto n = preview_scene_.node(key_id)) {
        n->get().transform.translation = glm::vec3(1.35F, 2.80F, 1.55F);
        n->get().light.color = glm::vec3(1.00F, 0.91F, 0.81F);
        n->get().light.intensity_candela = 17.0F;
        n->get().light.range = 10.0F;
    }
    const SceneNodeId fill_id = preview_scene_.create_node("StudioFill", SceneNodeKind::point_light, studio_light_rig_);
    if (auto n = preview_scene_.node(fill_id)) {
        n->get().transform.translation = glm::vec3(-1.65F, 1.88F, 2.20F);
        n->get().light.color = glm::vec3(0.74F, 0.84F, 1.00F);
        n->get().light.intensity_candela = 5.5F;
        n->get().light.range = 10.0F;
    }
    const SceneNodeId rim_id = preview_scene_.create_node("StudioRim", SceneNodeKind::point_light, studio_light_rig_);
    if (auto n = preview_scene_.node(rim_id)) {
        n->get().transform.translation = glm::vec3(-1.10F, 2.70F, -0.90F);
        n->get().light.color = glm::vec3(0.77F, 0.86F, 1.00F);
        n->get().light.intensity_candela = 13.0F;
        n->get().light.range = 7.5F;
    }
    studio_lights_ = {key_id,fill_id,rim_id};
    preview_node_id_ = preview_scene_.create_node("CharacterPreview", SceneNodeKind::model);
    for (auto& id : more_views_) {
        id = preview_scene_.create_node("CharacterView", SceneNodeKind::model);
        preview_scene_.node(id)->get().visible = false;
    }
    four_views_ = args.find_option("layout") == "quad";
    if (args.has_flag("face")) motion_.page = StudioPanel::face;
    else if ((imported_ && !motion_.has_body) || args.has_flag("animations")) motion_.page = StudioPanel::animations;
    else if (motion_.has_body && args.initial_workspace == CharacterStudioWorkspace::wardrobe_paint)
        motion_.page = StudioPanel::wardrobe;

    rebuild_preview_assets();
    preview_rebuild_requested_ = false;
    if (args.focus_face || motion_.page == StudioPanel::face || (imported_ && imported_->extent.y < .9F)) {
        focus_camera_face();
    } else if (imported_) {
        focus_camera_full_body();
    } else if (args.has_flag("closeup")) {
        focus_camera_full_body();
        const float h = std::clamp(package_.body.height_meters, 1.2F, 2.5F);
        orbit_target_ = glm::vec3(0.0F, h * 0.56F, 0.03F);
        orbit_distance_ = std::max(0.90F, h * 0.54F);
        orbit_azimuth_ = 0.24F;
        orbit_elevation_ = 0.06F;
        update_orbit_camera();
    } else {
        focus_camera_full_body();
    }

    // Flush initial package-loaded defaults before applying deterministic CLI preview overrides.
    if (!imported_) tool.on_frame_tick(*this, 0.0F);

    if (const auto prompt = args.find_option("kimodo-prompt")) {
        copy_cstr(motion_.prompt.data(), motion_.prompt.size(), *prompt);
        motion_.page = StudioPanel::animations;
    }

    if (const auto clip_opt = args.find_option("clip")) {
        if (!clip_opt->empty()) {
            if (clip_removed(*clip_opt)) throw std::runtime_error("Restore this clip from Removed first.");
            const auto take = std::ranges::find(motion_.takes,*clip_opt,&StudioMotion::Take::label);
            if (take == motion_.takes.end()) set_preview_clip(*clip_opt);
            else {
                motion_.select(*this,*take);
                while (motion_.process) {
                    motion_.poll(*this,tool);
                    if (motion_.process) SDL_Delay(20);
                }
                if (!motion_.last_error.empty()) throw std::runtime_error(motion_.last_error);
            }
        }
    }
    if (const auto time_opt = args.find_option("anim-time")) {
        if (const auto parsed = parse_finite_float(*time_opt)) {
            set_preview_time(std::max(0.0F, *parsed));
            set_preview_paused(true);
        }
    }
    if (const auto jaw = args.find_option("jaw-open")) {
        preview_facial_.jaw_open = std::clamp(parse_finite_float(*jaw).value_or(0.F), 0.F, 1.F);
    }
    if (const auto blink = args.find_option("eye-blink")) {
        preview_facial_.eye_blink = std::clamp(parse_finite_float(*blink).value_or(0.F), 0.F, 1.F);
    }
    if (!imported_ && args.has_flag("motion-matching")) {
        preview_matching_ = true;
        if (const auto speed = args.find_option("motion-speed")) {
            motion_intent_.local_velocity.y = parse_finite_float(*speed).value_or(0.0F);
        }
        if (const auto turn = args.find_option("motion-turn")) {
            motion_intent_.yaw_rate = parse_finite_float(*turn).value_or(0.0F);
        }
    }
    bool camera_adjusted = false;
    if (const auto target_y_opt = args.find_option("camera-target-y")) {
        if (const auto ty = parse_finite_float(*target_y_opt)) {
            orbit_target_.y = std::clamp(*ty, 0.05F, 2.6F);
            camera_adjusted = true;
        }
    }
    if (const auto target = args.find_option("camera-target-z")) {
        if (const auto value = parse_finite_float(*target)) {
            orbit_target_.z = std::clamp(*value, -2.6F, 2.6F);
            camera_adjusted = true;
        }
    }
    if (const auto pitch = args.find_option("pitch-deg")) {
        if (const auto value = parse_finite_float(*pitch)) {
            orbit_elevation_ = glm::radians(*value);
            camera_adjusted = true;
        }
    }
    if (const auto dist_opt = args.find_option("camera-distance")) {
        if (const auto dist = parse_finite_float(*dist_opt)) {
            orbit_distance_ = *dist;
            camera_adjusted = true;
        }
    }
    if (const auto zoom_opt = args.find_option("zoom")) {
        if (const auto zoom = parse_finite_float(*zoom_opt)) {
            if (*zoom > 0.05F) {
                orbit_distance_ /= std::clamp(*zoom, 0.20F, 6.0F);
                camera_adjusted = true;
            }
        }
    }
    if (const auto yaw_opt = args.find_option("yaw-deg")) {
        if (const auto yaw_deg = parse_finite_float(*yaw_opt)) {
            orbit_azimuth_ = glm::radians(*yaw_deg);
            camera_adjusted = true;
        }
    }
    if (camera_adjusted) {
        update_orbit_camera();
    }
    if (args.has_flag("rig-overlay")) {
        set_show_skeleton_overlay(true);
    }
    if (args.has_flag("tailor")) open_tailoring();

    if (args.ollama.enable_network) {
        trigger_ollama_probe_async();
    }
    if (mcp_stdio_enabled_) {
        start_mcp_reader();
    }
    running_ = true;
}

void CharacterStudioShell::shutdown_gui() noexcept {
    motion_.stop();
    motion_dir_.reset();
    running_ = false;
    brush_preview_worker_.stop();
    gnm_edit_dir_.reset();
    stop_mcp_reader();
    ai_thread_.request_stop();
    if (ai_thread_.joinable()) {
        ai_thread_.join();
    }

    static_cast<void>(renderer_.wait_idle());

    unregister_viewport_texture();
    shutdown_render_gui();
    ui_kit_.shutdown();

    if (imgui_initialized_ && ImGui::GetCurrentContext() != nullptr) {
        if (ImGui::GetIO().BackendPlatformUserData != nullptr) {
            ImGui_ImplSDL3_Shutdown();
        }
        ImGui::DestroyContext();
        imgui_initialized_ = false;
    }

    audio_.shutdown();
    renderer_.shutdown();

    if (window_.handle != nullptr) {
        SDL_DestroyWindow(window_.handle);
        window_.handle = nullptr;
    }
    if (sdl_initialized_) {
        SDL_Quit();
        sdl_initialized_ = false;
    }
    preview_temp_dir_.reset();
    if (original_stdout_buffer_) {
        std::cout.rdbuf(&original_stdout_buffer_->get());
        original_stdout_buffer_.reset();
    }
}

void CharacterStudioShell::initialize_render_gui() {
    gui_.initialize(renderer_, false);
    known_swapchain_generation_ = renderer_.swapchain_generation();
}

void CharacterStudioShell::shutdown_render_gui() noexcept {
    cloth_preview_.destroy(imgui_initialized_);
    gui_.shutdown();
}

void CharacterStudioShell::register_viewport_texture() {
    viewport_texture_ = gui_.register_viewport(renderer_);
    known_viewport_generation_ = renderer_.editor_viewport_generation();
}

void CharacterStudioShell::unregister_viewport_texture() noexcept {
    gui_.unregister_texture(viewport_texture_);
}

void CharacterStudioShell::synchronize_renderer_textures() {
    if (renderer_.swapchain_generation() != known_swapchain_generation_) {
        if (gui_.requires_restart(renderer_)) {
            if (!renderer_.wait_idle()) throw std::runtime_error("Unable to wait for in-flight UI resources");
            unregister_viewport_texture();
            shutdown_render_gui();
            ImGui_ImplSDL3_Shutdown();
            if (!RenderGui::initialize_platform(window_.handle)) {
                throw std::runtime_error("Unable to restart ImGui SDL3 backend after resize.");
            }
            initialize_render_gui();
            register_viewport_texture();
            return;
        }
        known_swapchain_generation_ = renderer_.swapchain_generation();
    }
    if (renderer_.editor_viewport_generation() != known_viewport_generation_) {
        unregister_viewport_texture();
        register_viewport_texture();
    }
}

void CharacterStudioShell::bake_brush_preview(const CharacterPackage& package, BakedPreview& preview,
    std::stop_token stop) {
    if (!stop.stop_requested() && preview.directory.create("nane_character_brush", preview.error) &&
        cook_character_preview(package, preview.directory.dir, preview.report, preview.geometry, preview.error) &&
        !stop.stop_requested() && preview.surface.build(std::move(preview.geometry.mesh), preview.error) &&
        !stop.stop_requested()) {
        preview.prepared = prepare_model_asset(preview.directory.dir / "assets",
            preview.report.model_asset_relative.generic_string());
        if (!preview.prepared.model) preview.error = preview.prepared.error;
    }
}

bool CharacterStudioShell::update_brush_preview() {
    bool installed = false;
    if (!left_mouse_dragging_tool_ && brush_preview_.dirty() && brush_preview_worker_.pending())
        brush_preview_worker_.invalidate();
    if (auto result = brush_preview_worker_.take()) {
        if (!brush_preview_.dirty() || left_mouse_dragging_tool_) {
            if (result->error.empty()) {
                install_preview(std::move(*result));
                installed = preview_error_.empty();
            } else if (!brush_preview_.dirty()) {
                brush_preview_.reset();
                preview_error_ = std::move(result->error);
                set_status("Preview bake error: " + preview_error_, EditorTone::danger);
            }
        }
    }
    if (!brush_preview_worker_.busy() && brush_preview_.due(left_mouse_dragging_tool_)) {
        brush_preview_worker_.submit(package_);
        brush_preview_.submitted();
        preview_error_.clear();
    }
    return installed;
}

void CharacterStudioShell::rebuild_preview_assets() {
    brush_preview_worker_.invalidate();
    brush_preview_.reset();
    left_mouse_dragging_tool_ = false;
    if (imported_) {
        renderer_.reset_editor_asset_cache();
        preview_surface_ = {};
        preview_error_.clear();
        preview_model_rel_ = imported_->model;
        sync_views();
        if (auto node = preview_scene_.node(preview_node_id_)) {
            node->get().asset_path = preview_model_rel_;
            node->get().transform = SceneTransform{};
        }
        if (auto rig = preview_scene_.node(studio_light_rig_)) {
            rig->get().transform.translation = imported_->center +
                glm::vec3(0.F, .5F * imported_->extent.y - 1.72F, 0.F);
        }
        preview_scene_.mark_content_changed();
        submitted_scene_revision_ = 0U;
        set_bind_pose(imported_->skeleton, preview_pose_);
        if (imported_->extent.y < .9F) focus_camera_face();
        else focus_camera_full_body();
        frame_loaded_character_ = false;
        return;
    }
    sanitize_character_package(package_);
    BakedPreview preview;
    if (!cook_character_preview(package_, preview_temp_dir_.dir, preview.report,
            preview.geometry, preview_error_) ||
        !preview.surface.build(std::move(preview.geometry.mesh), preview_error_)) {
        set_status("Preview bake error: " + preview_error_, EditorTone::danger);
        return;
    }
    install_preview(std::move(preview));
}

void CharacterStudioShell::install_preview(BakedPreview&& preview) {
    if (!preview.directory.dir.empty()) {
        if (!renderer_.replace_editor_preview_model(preview.prepared, preview_error_)) {
            submitted_scene_revision_ = 0U;
            if (!brush_preview_.dirty()) brush_preview_.reset();
            set_status("Preview upload failed: " + preview_error_, EditorTone::danger);
            return;
        }
        preview_temp_dir_ = std::move(preview.directory);
        brush_preview_.published();
    } else {
        renderer_.reset_editor_asset_cache();
    }
    preview_model_rel_ = preview.report.model_asset_relative.generic_string();
    sync_views();
    if (auto node = preview_scene_.node(preview_node_id_)) {
        node->get().asset_path = preview_model_rel_;
        node->get().transform = SceneTransform{};
    }
    if (auto rig = preview_scene_.node(studio_light_rig_)) {
        rig->get().transform.translation = glm::vec3(0.F, package_.body.height_meters - 1.70F, 0.F);
    }
    preview_scene_.mark_content_changed();
    submitted_scene_revision_ = 0U;
    preview_matches_document_ = true;
    preview_error_.clear();
    hair_motion_ = {};
    preview_surface_ = std::move(preview.surface);
    // Bone indices change when the detail tier or groom changes. Rebind by name.
    auto previous = std::move(package_.morph_controls);
    package_.morph_controls.clear();
    const auto& bones = preview_mesh().skeleton.bones;
    for (std::size_t i = 0; i < bones.size(); ++i) {
        if (!bones[i].name.starts_with("morph:")) continue;
        const auto name = bones[i].name.substr(6);
        const auto it = std::ranges::find(previous, name, &CharacterMorphControl::name);
        auto label = name;
        std::ranges::replace(label, '_', ' ');
        auto& c = package_.morph_controls.emplace_back(i, name, std::move(label));
        if (it != previous.end()) { c.pinned = it->pinned; c.value = it->value; }
    }
    displayed_surface_valid_ = false;
    preview_clips_ = std::move(preview.geometry.clips);
    motion_.sync_identity(package_.gnm_head);
    if (frame_loaded_character_ || !preview_height_meters_) motion_.attach(*this);
    else if (!motion_.current.empty()) motion_.update_preview(*this);
    motion_player_ = {};
    set_bind_pose(preview_mesh().skeleton, preview_pose_);
    if (frame_loaded_character_) {
        if (motion_.page == StudioPanel::face) focus_camera_face();
        else focus_camera_full_body();
        frame_loaded_character_ = false;
    } else if (preview_height_meters_ > 0.0F && preview_height_meters_ != package_.body.height_meters) {
        // Keep the same framing when a new stature moves the face in the viewport.
        const float scale = package_.body.height_meters / preview_height_meters_;
        orbit_target_ *= scale;
        orbit_distance_ *= scale;
        update_orbit_camera();
    }
    preview_height_meters_ = package_.body.height_meters;
}

void CharacterStudioShell::draw_motion_matching_controls() {
    if (ImGui::Checkbox("Preview motion matching", &preview_matching_)) {
        motion_player_ = {};
        hair_motion_ = {};
        if (preview_matching_) bind_pose_override_ = false;
    }
    if (!preview_matching_) return;
    ImGui::SliderFloat("Forward speed", &motion_intent_.local_velocity.y, 0.0F,
                       package_.acting.run_speed_mps, "%.2f m/s");
    ImGui::SliderFloat("Turn rate", &motion_intent_.yaw_rate, -3.14F, 3.14F, "%.2f rad/s");
    if (motion_player_.clip_index < preview_clips_.size()) {
        ImGui::Text("Matched %s   %.2f s", preview_clips_[motion_player_.clip_index].name.c_str(),
                    motion_player_.time);
    }
}

void CharacterStudioShell::set_grid_visible(bool enabled) {
    show_grid_ = enabled;
    if (auto stage = preview_scene_.node(stage_id_)) {
        stage->get().asset_path = studio::stage_asset(show_grid_);
        stage->get().visible = stage_ready_ && !four_views_;
    }
    if (auto floor = preview_scene_.node(floor_id_)) {
        floor->get().visible = !stage_ready_ && !four_views_;
        floor->get().material.model = show_grid_ ? MaterialModel::prototype_grid : MaterialModel::standard;
    }
    preview_scene_.mark_content_changed();
    submitted_scene_revision_ = 0;
}

void CharacterStudioShell::update_orbit_camera() noexcept {
    // Centre the groom orbit on a lid or a group of roots for close inspection.
    orbit_distance_ = std::clamp(orbit_distance_, groom_ ? 0.12F : 0.35F, 128.0F);
    orbit_elevation_ = std::clamp(orbit_elevation_, -1.25F, 1.35F);

    const float cos_el = std::cos(orbit_elevation_);
    const glm::vec3 offset(
        cos_el * std::sin(orbit_azimuth_),
        std::sin(orbit_elevation_),
        cos_el * std::cos(orbit_azimuth_));
    // At macro distances the near plane would slice through the nose or
    // the hair. Continue zooming optically at a safe working distance.
    const float radius = std::max(.35F, orbit_distance_);
    if (groom_) {
        const auto lens = groom_->lens_fov;
        const float fov = radius==orbit_distance_?lens:
            glm::degrees(2.F*std::atan(std::tan(.5F*glm::radians(lens))*orbit_distance_/radius));
        if (std::abs(renderer_.vertical_fov_degrees()-fov)>.00001F)
            renderer_.set_vertical_fov_degrees(fov);
    }
    const glm::vec3 eye = orbit_target_ + offset * radius;
    const glm::vec3 forward = glm::normalize(orbit_target_ - eye);
    const float pitch = std::asin(std::clamp(forward.y, -0.99F, 0.99F));
    const float yaw = std::atan2(forward.z, forward.x);
    camera_ = FlyCamera(eye, yaw, pitch);
}

void CharacterStudioShell::focus_camera_full_body() noexcept {
    if (groom_) groom_->lens_fov=40.F;
    if (soma_) { soma_->camera_offset={}; soma_->hand_focus=-1; }
    static_cast<void>(renderer_.set_vertical_fov_degrees(40.0F));
    if (imported_) {
        orbit_target_ = imported_->center;
        orbit_distance_ = 1.65F * std::max({imported_->extent.x, imported_->extent.y, imported_->extent.z});
        orbit_azimuth_ = .14F;
        orbit_elevation_ = .03F;
        update_orbit_camera();
        return;
    }
    const float h = std::clamp(package_.body.height_meters, 1.2F, 2.5F);
    orbit_target_ = glm::vec3(0.0F, h * 0.50F, 0.0F);
    orbit_distance_ = std::max(2.15F, h * 1.88F);
    orbit_azimuth_ = 0.39F;
    orbit_elevation_ = 0.175F;
    update_orbit_camera();
}

void CharacterStudioShell::focus_camera_face() noexcept {
    if (groom_) groom_->lens_fov=34.F;
    if (soma_) { soma_->camera_offset={}; soma_->hand_focus=-1; }
    static_cast<void>(renderer_.set_vertical_fov_degrees(34.0F));
    if (imported_) {
        const auto size = imported_->extent;
        const float head = std::min(.235F, size.y * .63F);
        orbit_target_ = imported_->center + glm::vec3(0.F, size.y*.5F - head*.55F, .22F*size.z);
        orbit_distance_ = 2.55F*head;
        orbit_azimuth_ = -.16F;
        orbit_elevation_ = .01F;
        update_orbit_camera();
        return;
    }
    const float h = std::clamp(package_.body.height_meters, 1.2F, 2.5F);
    glm::vec3 target(0.0F, h * 0.905F, 0.03F);
    if (preview_mesh().skeleton.bones.size() > 44U) {
        const glm::vec3 eye_l = glm::vec3(
            glm::inverse(preview_mesh().skeleton.bones[43].inverse_bind_matrix)[3]);
        const glm::vec3 eye_r = glm::vec3(
            glm::inverse(preview_mesh().skeleton.bones[44].inverse_bind_matrix)[3]);
        const glm::vec3 eye_mid = 0.5F * (eye_l + eye_r);
        if (std::isfinite(eye_mid.y) && eye_mid.y > 0.5F) {
            target = eye_mid + glm::vec3(0.0F, -0.015F, 0.010F);
        }
    }
    orbit_target_ = target;
    orbit_distance_ = (package_.gnm_head.empty() ? .50F : .57F) * (h / 1.78F) * package_.body.face.head_scale;
    orbit_azimuth_ = 0.16F;
    orbit_elevation_ = 0.04F;
    update_orbit_camera();
}

void CharacterStudioShell::start_speech_preview(SynthesizedSpeechClip clip) {
    stop_speech_preview();
    if (clip.mono_pcm.empty()) {
        return;
    }
    AudioPlayParams params{};
    params.volume = 0.85F;
    std::string err;
    speech_voice_ = audio_.play_pcm_clip(
        clip.line_id, clip.mono_pcm, 1U, params, err);
    active_speech_ = std::move(clip);
    speech_elapsed_ = 0.0F;
}

void CharacterStudioShell::stop_speech_preview() noexcept {
    if (audio_.is_voice_active(speech_voice_)) {
        audio_.stop_voice(speech_voice_, 0.02F);
    }
    speech_voice_ = AudioVoiceHandle{};
    active_speech_.reset();
    speech_elapsed_ = 0.0F;
}

void CharacterStudioShell::set_status(std::string message, EditorTone tone) {
    status_message_ = std::move(message);
    status_tone_ = tone;
}

void CharacterStudioShell::trigger_ollama_probe_async() {
    if (ai_in_flight_.exchange(true)) {
        return;
    }
    const OllamaBridgeConfig cfg = ollama_;
    ai_thread_ = std::jthread([this, cfg](std::stop_token /*st*/) {
        const OllamaStatus probe = probe_ollama_status(cfg);
        std::lock_guard<std::mutex> lock(ai_mutex_);
        ai_completed_probe_ = probe;
        ai_completed_kind_ = PendingAiKind::probe;
    });
}

void CharacterStudioShell::enqueue_ai_generation(
    std::string description,
    AiTaskCallback worker_fn) {
    if (ai_in_flight_.exchange(true)) {
        set_status("AI worker busy; wait for current generation to finish.", EditorTone::warning);
        return;
    }
    set_status("AI generating: " + description + "...", EditorTone::info);
    ai_source_revision_ = package_revision_;
    CharacterPackage snapshot = package_;
    const OllamaBridgeConfig cfg = ollama_;
    ai_thread_ = std::jthread([this, cfg, snapshot = std::move(snapshot), fn = std::move(worker_fn)](
                                  std::stop_token /*st*/) mutable {
        CharacterAiGenerationResult result{};
        const bool ok = fn(cfg, snapshot, result);
        std::lock_guard<std::mutex> lock(ai_mutex_);
        ai_completed_package_ = std::move(snapshot);
        ai_completed_result_ = std::move(result);
        ai_completed_success_ = ok;
        ai_completed_kind_ = PendingAiKind::generate;
    });
}

void CharacterStudioShell::poll_ai_completion(ICharacterStudioTool& tool) {
    PendingAiKind kind = PendingAiKind::none;
    OllamaStatus probe{};
    CharacterPackage gen_pkg{};
    CharacterAiGenerationResult gen_res{};
    bool gen_ok = false;

    {
        std::lock_guard<std::mutex> lock(ai_mutex_);
        if (ai_completed_kind_ == PendingAiKind::none) {
            return;
        }
        kind = ai_completed_kind_;
        ai_completed_kind_ = PendingAiKind::none;
        if (kind == PendingAiKind::probe) {
            probe = std::move(ai_completed_probe_);
        } else {
            gen_pkg = std::move(ai_completed_package_);
            gen_res = std::move(ai_completed_result_);
            gen_ok = ai_completed_success_;
        }
    }

    if (ai_thread_.joinable()) {
        ai_thread_.join();
    }
    ai_in_flight_.store(false);

    if (kind == PendingAiKind::probe) {
        ollama_status_ = std::move(probe);
        if (ollama_status_.reachable && ollama_.model.empty() &&
            !ollama_status_.active_model.empty()) {
            ollama_.model = ollama_status_.active_model;
        }
        return;
    }

    if (!gen_ok) {
        set_status("AI error: " + gen_res.diagnostic, EditorTone::danger);
        return;
    }
    if (ai_source_revision_ != package_revision_) {
        set_status("AI result discarded because the character was edited or switched during generation.",
            EditorTone::warning);
        return;
    }
    package_ = std::move(gen_pkg);
    preview_matches_document_ = false;
    mark_package_dirty();
    preview_rebuild_requested_ = true;
    tool.on_package_loaded(package_);
    set_status(
        std::string(gen_res.used_ollama ? "[Ollama] " : "[Offline AI] ") + gen_res.summary,
        gen_res.used_ollama ? EditorTone::success : EditorTone::info);
}

void CharacterStudioShell::update_window_title() noexcept {
    title_dirty_state_ = package_dirty_;
    title_slug_state_ = package_.identity.slug;
    if (window_.handle == nullptr) {
        return;
    }
    const std::string title = window_title_base_ + " - " +
        package_.identity.display_name + " (" + package_.identity.slug + ")" +
        (package_dirty_ ? " *" : "");
    SDL_SetWindowTitle(window_.handle, title.c_str());
}

void CharacterStudioShell::refresh_project_characters() {
    project_characters_.clear();
    const auto discovered = discover_project_character_packages(project_directory_);
    auto make_label = [](const std::filesystem::path& p) {
        if (ImportedCharacter::accepts(p)) return path_utf8(p.stem().stem());
        auto name = path_utf8(p.filename());
        static constexpr std::string_view suffix = ".nanechar.json";
        if (name.size() > suffix.size() && name.ends_with(suffix)) {
            name.resize(name.size() - suffix.size());
        }
        return name;
    };
    for (const auto& p : discovered) {
        project_characters_.push_back(DiscoveredCharacterEntry{p, make_label(p)});
    }
    motion_.scan(*this);
    if (!character_path_.empty()) {
        std::error_code ec;
        const std::filesystem::path cur_norm =
            std::filesystem::weakly_canonical(character_path_, ec);
        const std::filesystem::path cur_cmp =
            ec ? character_path_.lexically_normal() : cur_norm;
        bool found = false;
        for (const auto& e : project_characters_) {
            std::error_code e_ec;
            const std::filesystem::path e_norm =
                std::filesystem::weakly_canonical(e.path, e_ec);
            const std::filesystem::path e_cmp = e_ec ? e.path.lexically_normal() : e_norm;
            if (e_cmp == cur_cmp) {
                found = true;
                break;
            }
        }
        if (!found && (package_dirty_ || std::filesystem::is_regular_file(character_path_,ec))) {
            project_characters_.push_back(
                DiscoveredCharacterEntry{character_path_, make_label(character_path_)});
        }
    }
}

bool CharacterStudioShell::load_character_file(
    const std::filesystem::path& selected,
    ICharacterStudioTool& tool,
    std::string& error) {
    if (motion_.process) { error = "Wait for the animation job or cancel it."; return false; }
    auto path = selected;
    if (motion_.dev.workspace && !selected.empty() && selected.is_relative() && ImportedCharacter::accepts(selected)) {
        if (*selected.begin()=="characters") path=project_directory_/"assets"/selected;
        if (*selected.begin()=="assets") path=project_directory_/selected;
    }
    if (path.extension()==".nanestudio") {
        const auto logical=project_directory_/"assets/characters"/path.stem()/(path.stem().wstring()+L".naneasset.json");
        std::error_code ec;
        if (!motion_.dev.workspace || !std::filesystem::equivalent(path,motion_.dev.archive(logical),ec)) {
            error="Select this Dev V2 project's art/studio/characters/<slug>.nanestudio archive.";
            set_status(error,EditorTone::danger);
            return false;
        }
        path=logical;
    }
    if (motion_.dev.workspace && ImportedCharacter::accepts(path)) {
        path=std::filesystem::absolute(path).lexically_normal();
        try {
            const auto local=motion_.dev.open(path);
            const auto package=project_directory_/"characters"/(path.stem().stem().wstring()+L".nanechar.json");
            if (local==path && path.parent_path()==project_directory_/"assets/characters"/path.stem().stem() &&
                std::filesystem::is_regular_file(package)) path=package;
        } catch (const std::exception& e) {
            error=e.what();
            set_status(error,EditorTone::danger);
            return false;
        }
    }
    CharacterPackage loaded{};
    std::optional<ImportedCharacter> model;
    bool opening_portrait = false;
    bool new_document = false;
    // Prefer the editable document when opening a linked portrait or a Studio
    // cook. A name match alone must never swap in an unrelated character.
    if (ImportedCharacter::accepts(selected) && !motion_.dev.workspace) {
        const auto filename = selected.stem().stem().wstring() + L".nanechar.json";
        const auto folder = selected.parent_path();
        const auto source = folder / "source" / filename;
        const auto linked = folder.parent_path() / "characters" / filename;
        std::error_code ec;
        const auto owner = folder.parent_path();
        const auto document = owner.parent_path().parent_path() / (owner.filename().wstring()+L".naneasset.json");
        if (owner.parent_path().filename() == "_studio_versions" &&
            (selected.filename() == "game.naneasset.json" || selected.filename() == "studio.naneasset.json") &&
            std::filesystem::is_regular_file(document, ec) &&
            std::filesystem::equivalent(motion_.active_model(document), folder/"studio.naneasset.json", ec)) {
            // A previously copied path to the active revision still opens its owner.
            path = document;
        } else if (owner.parent_path().filename() == "heads" && StudioMotion::studio_head(selected) &&
            std::filesystem::equivalent(owner.parent_path(), project_directory_ / "characters/heads", ec)) {
            // Older portraits may predate the first save of their character.
            // Open them for editing without replacing a different saved head.
            opening_portrait = true;
            const auto slug = sanitize_character_slug(path_utf8(owner.filename()));
            for (unsigned i = 0; i < 1000; ++i) {
                const auto name = i == 0 ? slug : slug + "_portrait_" + std::to_string(i);
                const auto candidate = default_character_package_path(project_directory_, name);
                if (trashed_package(project_directory_,candidate.filename())) continue;
                if (!std::filesystem::exists(candidate, ec)) {
                    if (ec) { error = ec.message(); return false; }
                    loaded = make_default_character_package(name, name);
                    loaded.gnm_head = selected;
                    new_document = true;
                    path = candidate;
                    break;
                }
                CharacterPackage saved;
                std::string diagnostic;
                if (load_character_package_file(candidate, saved, diagnostic) && !saved.gnm_head.empty() &&
                    std::filesystem::equivalent(saved.gnm_head, selected, ec)) {
                    path = candidate;
                    break;
                }
            }
            if (path == selected) { error = "Cannot find a free portrait document name."; return false; }
        } else if (folder.filename() == "assets" && std::filesystem::is_regular_file(linked, ec)) {
            CharacterPackage candidate;
            std::string diagnostic;
            if (load_character_package_file(linked, candidate, diagnostic) && !candidate.gnm_head.empty() &&
                std::filesystem::equivalent(candidate.gnm_head, selected, ec)) path = linked;
        } else if (folder.parent_path().filename() == "characters" &&
                   folder.filename() == selected.stem().stem() &&
                   std::filesystem::is_regular_file(source, ec)) {
            const auto editable = folder.parent_path().parent_path().parent_path() / "characters" / filename;
            path = std::filesystem::is_regular_file(editable, ec) ? editable : source;
        }
    }
    if (ImportedCharacter::accepts(path)) {
        model.emplace();
        if (!model->load(motion_.active_model(path), error)) {
            set_status("Open failed: " + error, EditorTone::danger);
            return false;
        }
        loaded.identity.slug = path_utf8(path.stem().stem());
        loaded.identity.display_name = loaded.identity.slug;
        if (!loaded.identity.display_name.empty()) {
            auto& first = loaded.identity.display_name.front();
            if (first >= 'a' && first <= 'z') first = static_cast<char>(first - 'a' + 'A');
        }
    } else if (!new_document && !load_character_package_file(path, loaded, error)) {
        set_status("Load failed: " + error, EditorTone::danger);
        return false;
    }
    stop_speech_preview();
    leave_import();
    if (model) {
        imported_ = std::move(model);
        preview_clips_ = std::move(imported_->clips);
        preview_clip_name_ = preview_clips_.empty() ? "" : preview_clips_.front().name;
        preview_paused_ = true;
        preview_matching_ = bind_pose_override_ = preview_brush_visible_ = false;
        preview_time_ = 0.F;
        morph_filter_.fill(0);
        preview_pose_.bone_count = 0;
        left_mouse_dragging_tool_ = false;
        brush_preview_.reset();
        brush_preview_worker_.invalidate();
    }
    package_ = std::move(loaded);
    frame_loaded_character_ = true;
    preview_matches_document_ = false;
    ++package_revision_;
    character_path_ = path;
    package_dirty_ = new_document;
    last_cook_report_.reset();
    last_cook_verified_ = false;
    preview_rebuild_requested_ = true;
    if (!imported_) {
        tool.on_package_loaded(package_);
        tool.on_workspace_changed(*this, active_workspace_);
    }
    if (std::ranges::find(project_characters_, path, &DiscoveredCharacterEntry::path) == project_characters_.end())
        refresh_project_characters();
    if (imported_) motion_.attach(*this);
    motion_.page = opening_portrait ? StudioPanel::face :
        imported_ && !motion_.has_body ? StudioPanel::animations : StudioPanel::character;
    update_window_title();
    set_status("Loaded " + (imported_ ? imported_->model : path_utf8(character_path_.filename())), EditorTone::success);
    return true;
}

void CharacterStudioShell::apply_new_character(
    CharacterPackage pkg,
    const std::filesystem::path& path,
    ICharacterStudioTool& tool) {
    stop_speech_preview();
    leave_import();
    motion_.page = StudioPanel::character;
    sanitize_character_package(pkg);
    package_ = std::move(pkg);
    frame_loaded_character_ = true;
    preview_matches_document_ = false;
    character_path_ = path;
    mark_package_dirty();
    last_cook_report_.reset();
    last_cook_verified_ = false;
    preview_rebuild_requested_ = true;
    tool.on_package_loaded(package_);
    refresh_project_characters();
    update_window_title();
    set_status("Created new character '" + package_.identity.display_name + "'.", EditorTone::info);
}

bool CharacterStudioShell::save_character_as_slug(
    const std::string_view slug,
    std::string& error) {
    if (imported_) { error = "Use Save Pose for imported models."; return false; }
    const std::string clean_slug = sanitize_character_slug(slug);
    const auto original_path = character_path_;
    const auto original_slug = package_.identity.slug;
    package_.identity.slug = clean_slug.empty() ? package_.identity.slug : clean_slug;
    character_path_ = default_character_package_path(project_directory_, package_.identity.slug);
    if (!save_character(error)) {
        character_path_ = original_path;
        package_.identity.slug = original_slug;
        return false;
    }
    if (character_path_ != original_path || package_.identity.slug != original_slug) {
        ++package_revision_;
        preview_rebuild_requested_ = true;
    }
    return true;
}

bool CharacterStudioShell::save_character(std::string& error) {
    if (imported_) {
        const bool revision = motion_.saves_game_model(*this);
        if (!motion_.save_import(*this,error)) {
            set_status("Save failed: " + error, EditorTone::danger);
            return false;
        }
        package_dirty_ = false;
        update_window_title();
        set_status(revision ? motion_.notice : "Saved " + imported_->name + ".nanepose.json", EditorTone::success);
        return true;
    }
    return cook_to_project_with_options(CharacterCookOptions::model_only(), true, error);
}

bool CharacterStudioShell::cook_to_project_with_options(
    const CharacterCookOptions& opts,
    const bool verify_after_cook,
    std::string& error) {
    if (imported_) { error = "This model is already cooked."; return false; }
    const auto target = default_character_package_path(project_directory_,package_.identity.slug);
    if ((character_path_.empty() && std::filesystem::exists(target)) ||
        (trashed_package(project_directory_,target.filename()) && !std::filesystem::exists(target))) {
        error = "Choose an unused slug or restore the character from Trash.";
        set_status(error,EditorTone::warning);
        return false;
    }
    if (character_path_.empty()) character_path_ = target;
    if (motion_.building_head()) {
        error = "Wait for the GNM preview to finish or cancel it before saving.";
        set_status(error, EditorTone::warning);
        return false;
    }
    if (!motion_.publish_head(*this, error)) {
        set_status("Save failed: " + error, EditorTone::danger);
        return false;
    }

    auto cook_options = opts;
    cook_options.verify_before_publish = verify_after_cook;
    CharacterCookReport report{};
    if (!save_character_to_project(
            character_path_, package_, project_directory_, cook_options, report, error)) {
        last_cook_verified_ = false;
        set_status((opts.update_model_only ? "Save failed: " : "Cook failed: ") + error, EditorTone::danger);
        return false;
    }

    package_dirty_ = false;
    refresh_project_characters();
    update_window_title();
    last_cook_report_ = report;
    last_cook_verified_ = verify_after_cook;
    if (opts.update_model_only) {
        set_status("Saved character and updated assets/" + report.model_asset_relative.generic_string(), EditorTone::success);
        return true;
    }
    set_status(
        std::string(verify_after_cook ? "Cooked & verified " : "Cooked ") +
            std::to_string(report.cooked_file_count) +
            " files into assets/characters/" + report.character_slug,
        EditorTone::success);
    return true;
}

bool CharacterStudioShell::cook_to_project(std::string& error) {
    CharacterCookOptions opts{};
    opts.bake_voice_lines = true;
    opts.generate_prefabs = true;
    opts.generate_localization = true;
    opts.overwrite_existing = true;
    return cook_to_project_with_options(opts, true, error);
}

void CharacterStudioShell::leave_import() {
    if (!imported_) return;
    motion_.graft_base.clear();
    motion_.imported_head_dirty = false;
    motion_.has_body = false;
    motion_.has_portrait = false;
    gnm_edit_dir_.reset();
    imported_.reset();
    preview_clips_.clear();
    preview_clip_name_ = "idle";
    preview_time_ = 0.F;
    preview_paused_ = bind_pose_override_ = false;
    preview_pose_.bone_count = 0;
    preview_height_meters_ = 0.F;
}

void CharacterStudioShell::request_open(const std::filesystem::path& path, ICharacterStudioTool& tool) {
    if (motion_.process) { set_status("Wait for the animation job or cancel it.",EditorTone::warning); return; }
    if (ascii_lower(path_utf8(path.extension())) == ".blend") {
        motion_.start(*this,{{"action","blend"},{"source",path_utf8(path)}});
        return;
    }
    if (package_dirty_) {
        pending_unsaved_action_ = PendingUnsavedAction::switch_character;
        pending_switch_path_ = path;
        open_unsaved_modal_ = true;
        return;
    }
    std::string error;
    static_cast<void>(load_character_file(path, tool, error));
}

void CharacterStudioShell::choose_document(ICharacterStudioTool& tool, bool link_head) {
#ifdef _WIN32
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window_.handle), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = link_head ? L"Link a GNM OpenXR portrait to this body" : L"Open character or import a Nane model";
    dialog.lpstrFilter = link_head ? L"GNM portrait\0*.naneasset.json\0" :
                         L"Characters and models\0*.nanechar.json;*.nanestudio;*.naneasset.json;*.blend\0"
                         L"Human Generator\0*.blend\0"
                         L"Nane models\0*.naneasset.json\0Character packages\0*.nanechar.json\0";
    dialog.lpstrInitialDir = project_directory_.c_str();
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) {
        if (CommDlgExtendedError()) set_status("Could not open file picker.", EditorTone::danger);
        return;
    }
    const std::filesystem::path selected(path.data());
    if (!link_head) { request_open(selected, tool); return; }
    auto original = package_;
    package_.gnm_head = selected;
    package_.gnm_two_view = false;
    package_.morph_controls.clear();
    rebuild_preview_assets();
    if (!preview_error_.empty()) {
        package_ = std::move(original);
        return;
    }
    mark_package_dirty();
    focus_camera_face();
    set_status("Linked " + path_utf8(selected.filename()), EditorTone::success);
#else
    (void)tool;
    set_status("Drop a character file onto the viewport.", EditorTone::info);
#endif
}

void CharacterStudioShell::sample_imported_pose() {
    const auto& skeleton = imported_->skeleton;
    const auto clip = std::ranges::find(preview_clips_, preview_clip_name_, &AnimationClip::name);
    if (bind_pose_override_ || clip == preview_clips_.end()) {
        set_bind_pose(skeleton, preview_pose_);
    } else {
        if (preview_time_ > clip->duration_seconds)
            preview_time_ = wrap_clip_time(preview_time_, clip->duration_seconds, clip->looping);
        sample_animation_clip(skeleton, *clip, preview_time_, false, preview_pose_);
    }
    imported_->apply_controls(preview_pose_);
    for (auto& c : imported_->controls) {
        if (!c.pinned && c.bone < preview_pose_.bone_count)
            c.value = std::clamp(preview_pose_.local[c.bone].translation.x, -1.F, 1.F);
    }
    compute_skinning_matrices(skeleton, preview_pose_);
    renderer_.set_skinned_model_pose(preview_node_id_, preview_model_rel_, preview_pose_.active_skin_matrices());
}

// Quick fabric changes keep the fitted sheet and skin weights. Only Tailor
// should re-drape a saved piece or change the cut of its individual panels.
void CharacterStudioShell::change_garment(tailoring::Id slot, std::optional<glm::vec3> tint,
                                          std::optional<tailoring::Id> fabric, bool remove) {
    if (!imported_ || !motion_.has_body || !tailoring_available() || tailoring_)
        throw std::runtime_error("Open a GNM Body in the project and finish editing first.");
    if (!remove && !tint && !fabric) throw std::runtime_error("Choose a tint or fabric.");
    if (tint && !(glm::all(glm::greaterThanEqual(*tint,glm::vec3(0))) &&
                  glm::all(glm::lessThanEqual(*tint,glm::vec3(1)))))
        throw std::runtime_error("Use RGB values between 0 and 1.");
    const auto& key = imported_->model;
    const auto asset = imported_->root/std::filesystem::path(std::u8string(key.begin(),key.end()));
    auto clothes = tailoring::load_gnm_outfit(asset,tailoring::Id(imported_->skeleton.bones.size()));
    const auto it = std::ranges::find_if(clothes,[slot](const auto& item){return item.pattern.slot == slot;});
    if (it == clothes.end()) throw std::runtime_error("Choose an equipped garment.");
    if (remove) clothes.erase(it);
    else {
        if (fabric) {it->sheet.loft.clear();it->sheet.gauge.clear();}
        for (auto& panel : it->pattern.panels) {
            if (tint) panel.fabric.color = *tint;
            if (fabric) tailoring::set_fabric(panel.fabric,*fabric);
        }
    }
    apply_tailoring(std::move(clothes));
}

void CharacterStudioShell::draw_gnm_wardrobe(bool properties) {
    using namespace tailoring;
    if (!imported_ || !motion_.has_body) return;
    if (motion_.profile_path.empty()) {
        ImGui::TextWrapped("Open the editable GNM Body to edit its wardrobe. Dev V2 needs the matching .nanestudio archive.");
        return;
    }
    ImGui::BeginDisabled(!tailoring_available() || tailoring_.has_value());
    if (!properties) {
        draw_tailoring_patterns();
        ImGui::TextWrapped("Adjust seams, pins and individual panels. Ctrl+S in Studio saves the outfit with the character.");
    } else {
        ImGui::SeparatorText("Base layer");
        auto& draft_colors = motion_.body_edit;
        studio::property("Top");
        ImGui::ColorEdit3("##base-top",draft_colors.base_top.data(),ImGuiColorEditFlags_NoLabel);
        studio::property("Leggings");
        ImGui::ColorEdit3("##base-bottom",draft_colors.base_bottom.data(),ImGuiColorEditFlags_NoLabel);
        const bool changed = motion_.body.base_top != draft_colors.base_top ||
                             motion_.body.base_bottom != draft_colors.base_bottom;
        if (studio::action("Apply base colors",changed))
            motion_.build_body(*this,{{"base_top",draft_colors.base_top},{"base_bottom",draft_colors.base_bottom}});
        ImGui::SeparatorText("Equipped garments");
        bool equipped = false;
        for (Id slot=0; slot<slots.size(); ++slot) {
            auto& tint = garment_tints_[slot];
            if (!tint) continue;
            equipped = true;
            ImGui::PushID(static_cast<int>(slot));
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(studio::blue,"%s",slots[slot]);
            ImGui::SameLine(90);
            if (ImGui::Button("Edit fit")) {
                open_tailoring();
                if (tailoring_) {
                    try { tailoring_->choose(slot); }
                    catch (const std::exception& e) { tailoring_.reset(); set_status(e.what(),EditorTone::danger); }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove...")) ImGui::OpenPopup("Remove garment");
            bool remove = false;
            if (ImGui::BeginPopup("Remove garment")) {
                ImGui::Text("Remove the %s garment and pattern?",slots[slot]);
                if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::SameLine();
                if (ImGui::Button("Remove")) { remove = true; ImGui::CloseCurrentPopup(); }
                ImGui::EndPopup();
            }
            studio::property("Tint");
            ImGui::ColorEdit3("##tint",&tint->x,ImGuiColorEditFlags_NoLabel);
            const bool recolor = ImGui::IsItemDeactivatedAfterEdit();
            studio::property("Fabric");
            std::optional<Id> preset;
            if (ImGui::BeginCombo("##fabric","Apply preset...")) {
                for (Id i=0; i<fabrics.size(); ++i)
                    if (ImGui::Selectable(fabrics[i])) preset = i;
                ImGui::EndCombo();
            }
            ImGui::Separator();
            ImGui::PopID();
            if (remove || recolor || preset) {
                try { change_garment(slot,recolor ? tint : std::nullopt,preset,remove); }
                catch (const std::exception& e) { set_status(e.what(),EditorTone::danger); }
                break;
            }
        }
        ImGui::TextWrapped("%s",equipped ? "Tint and fabric apply to all panels of a garment." :
                           "No garments yet. Choose a pattern above or open a saved pattern in Tailor.");
    }
    ImGui::EndDisabled();
}

void CharacterStudioShell::draw_model_inspector() {
    const auto& doc = *imported_;
    ui_kit_.section_header(EditorIcon::cube, "Imported character");
    ImGui::TextWrapped("%s", doc.model.c_str());
    ImGui::Spacing();
    ImGui::Text("%zu vertices    %zu triangles", doc.vertex_count, doc.triangle_count);
    const auto clip_count = static_cast<std::size_t>(std::ranges::count_if(preview_clips_,
        [&](const AnimationClip& clip) { return !clip_removed(clip.name); }));
    ImGui::Text("%zu bones    %zu morphs    %zu %s", doc.skeleton.bones.size(),
                doc.controls.size(), clip_count, clip_count == 1 ? "clip" : "clips");
    ImGui::Spacing();
    ui_kit_.section_header(EditorIcon::play, "Animation");
    if (clip_count == 0) ImGui::TextDisabled("No clips selected for preview");
    for (const auto& clip : preview_clips_) {
        if (clip_removed(clip.name)) continue;
        if (ImGui::Selectable(clip.name.c_str(), preview_clip_name_ == clip.name)) {
            set_preview_clip(clip.name);
            bind_pose_override_ = false;
        }
    }
    ImGui::Spacing();
    ui_kit_.section_header(EditorIcon::material, "Mesh and materials");
    if (ImGui::BeginTable("##parts", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("Part");
        ImGui::TableSetupColumn("Material");
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(doc.parts.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& part = doc.parts[static_cast<std::size_t>(i)];
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(part.name.c_str());
                ImGui::TableNextColumn();
                if (part.material_index < doc.materials.size())
                    ImGui::TextUnformatted(doc.materials[part.material_index].c_str());
            }
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("Right drag to orbit, middle drag to pan. Scroll to zoom.");
}

void CharacterStudioShell::draw_morph_editor() {
    auto& controls = imported_ ? imported_->controls : package_.morph_controls;
    ui_kit_.section_header(EditorIcon::cube, "Morph controls");
    if (controls.empty()) {
        ImGui::TextWrapped("This model has no morph targets.");
        return;
    }
    ImGui::TextWrapped("Adjust a slider to pin its value over the clip. Uncheck to follow the animation.");
    if (ImGui::Button("Clear pins")) {
        for (auto& c : controls) {
            if (c.pinned) { c.pinned = false; mark_package_dirty(); }
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.F);
    ImGui::InputTextWithHint("##FindMorph", "Filter morphs", morph_filter_.data(), morph_filter_.size());
    ImGui::Spacing();
    if (ImGui::BeginChild("##Morphs")) {
        for (auto& c : controls) {
            if (morph_filter_[0] && !ImStristr(c.label.c_str(), nullptr, morph_filter_.data(), nullptr) &&
                !ImStristr(c.name.c_str(), nullptr, morph_filter_.data(), nullptr)) continue;
            ImGui::PushID(static_cast<int>(c.bone));
            if (ImGui::Checkbox("##Pin", &c.pinned)) mark_package_dirty();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(std::max(74.F, ImGui::GetContentRegionAvail().x * .44F));
            if (ImGui::SliderFloat("##Weight", &c.value, -1.F, 1.F, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                c.pinned = true;
                mark_package_dirty();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(c.label.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void CharacterStudioShell::draw_model_timeline() {
    const auto clip = std::ranges::find(preview_clips_, preview_clip(), &AnimationClip::name);
    if (clip == preview_clips_.end() || !std::isfinite(clip->duration_seconds) || clip->duration_seconds <= 0.F) {
        ImGui::TextDisabled("No animation selected");
        return;
    }
    const float duration = clip->duration_seconds;
    const float time = preview_matching_ ? motion_player_.time : preview_time_;
    const float rate = std::clamp(clip->ticks_per_second, 1.F, 1000.F);
    const int count = static_cast<int>(std::clamp(std::round(duration * rate), 1.F, 1000000.F));
    const float local = time > duration ? wrap_clip_time(time, duration, clip->looping) : time;
    const float phase = std::clamp(local / duration, 0.f, 1.f);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float left = origin.x + 168.f;
    const float length = std::max(width - 178.f, 16.f);
    const float height = 56.f;
    const float x = left + length * phase;
    auto& d = *ImGui::GetWindowDrawList();
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const auto subtle = ImGui::GetColorU32(studio::muted);
    const auto red = ImGui::GetColorU32(ImVec4{.91f,.085f,.056f,1});
    const float y = origin.y;
    d.AddRectFilled(origin, {origin.x + width,y + height}, ImGui::GetColorU32(studio::canvas));
    d.AddRectFilled({left,y + 29},{left + length,y + 52}, ImGui::GetColorU32(studio::accent));
    d.AddRectFilled({left,y + 51},{x,y + 53}, ImGui::GetColorU32(studio::blue));
    char label[64]{};
    std::snprintf(label, sizeof(label), "%d / %d    %.1f fps", static_cast<int>(std::round(phase * count)), count, rate);
    d.AddText({origin.x + 8,y + 4}, ink, label);
    d.AddText({origin.x + 8,y + 32}, subtle, preview_matching_ ? "Motion matching" : "Animation");
    const float per_frame = length / static_cast<float>(count);
    int step = 1;
    while (per_frame * static_cast<float>(step) < 8.F) step *= 2;
    for (int i = 0; i <= count; i += step) {
        const bool major = i % (5 * step) == 0;
        const float tick = std::floor(left + per_frame * static_cast<float>(i));
        d.AddLine({tick,y + (major ? 16.f : 23.f)}, {tick,y + 27.f}, subtle);
        if (major && tick < left + length - 20) {
            std::snprintf(label, sizeof(label), "%d", i);
            d.AddText({tick + 2,y + 1}, subtle, label);
        }
    }
    d.PushClipRect({left,y+29},{left + length,y+53},true);
    d.AddText({left+7,y+32}, ink, clip->name.c_str());
    d.PopClipRect();
    d.AddLine({x,y+18},{x,y+height},red,1.5f);
    d.AddTriangleFilled({x-6,y+15},{x+6,y+15},{x,y+23},red);
    ImGui::SetCursorScreenPos({left,y});
    ImGui::InvisibleButton("##scrub", {length,height});
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive() && !preview_matching_) {
        preview_paused_ = true;
        bind_pose_override_ = false;
        set_preview_time(duration * std::clamp((ImGui::GetIO().MousePos.x-left) / length, 0.f, 1.f));
    }
}

void CharacterStudioShell::handle_sdl_event(
    const SDL_Event& event,
    ICharacterStudioTool& tool) {
    if (imgui_initialized_) {
        ImGui_ImplSDL3_ProcessEvent(&event);
    }
    if (soma_) {
        if (event.type==SDL_EVENT_QUIT || (event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
            event.window.windowID==main_window_id_)) soma_->ask_close=true;
        if (event.type==SDL_EVENT_DROP_FILE || event.type==SDL_EVENT_KEY_DOWN ||
            event.type==SDL_EVENT_QUIT || event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
    }
    if (groom_) {
        if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
            event.window.windowID == main_window_id_)) groom_->ask_close=true;
        if (event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_KEY_DOWN ||
            event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
    }
    if (tailoring_) {
        if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
            event.window.windowID == main_window_id_)) tailoring_->ask_close=true;
        if (event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_KEY_DOWN ||
            event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
    }
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) {
        const std::string_view filename(event.drop.data);
        request_open(std::filesystem::path(std::u8string(filename.begin(), filename.end())), tool);
        return;
    }
    if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
        event.window.windowID == main_window_id_)) {
        if (package_dirty_) {
            pending_unsaved_action_ = PendingUnsavedAction::close;
            open_unsaved_modal_ = true;
        } else {
            running_ = false;
        }
        return;
    }
    if ((event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
         event.type == SDL_EVENT_WINDOW_RESIZED) &&
        event.window.windowID == main_window_id_) {
        renderer_.request_resize();
        return;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
        imgui_initialized_ && !ImGui::GetIO().WantTextInput) {
        const SDL_Keymod mods = SDL_GetModState();
        const bool ctrl = (mods & SDL_KMOD_CTRL) != 0;
        const bool alt = (mods & SDL_KMOD_ALT) != 0;
        if (ctrl && event.key.key == SDLK_O) {
            choose_document(tool);
        } else if (ctrl && event.key.key == SDLK_S) {
            std::string err;
            static_cast<void>(save_character(err));
        } else if (ctrl && event.key.key == SDLK_N) {
            if (package_dirty_) {
                pending_unsaved_action_ = PendingUnsavedAction::create_new;
                pending_switch_path_.clear();
                open_unsaved_modal_ = true;
            } else {
                copy_cstr(new_char_name_buf_.data(), new_char_name_buf_.size(), "New Character");
                copy_cstr(new_char_slug_buf_.data(), new_char_slug_buf_.size(), "new_character");
                open_new_char_modal_ = true;
            }
        } else if (imported_ && event.key.key >= SDLK_1 && event.key.key <= SDLK_4 &&
                   (!motion_.has_body || event.key.key > SDLK_2)) {
            return;
        } else if (!ctrl && !alt && event.key.key == SDLK_1) {
            set_workspace(CharacterStudioWorkspace::anatomy_groom, &tool);
        } else if (!ctrl && !alt && event.key.key == SDLK_2) {
            set_workspace(CharacterStudioWorkspace::wardrobe_paint, &tool);
        } else if (!ctrl && !alt && event.key.key == SDLK_3) {
            set_workspace(CharacterStudioWorkspace::acting_dialogue, &tool);
        } else if (!ctrl && !alt && event.key.key == SDLK_4) {
            set_workspace(CharacterStudioWorkspace::cook_export, &tool);
        } else if (event.key.key == SDLK_F) {
            focus_camera_full_body();
        } else if (event.key.key == SDLK_G) {
            focus_camera_face();
        } else if (event.key.key == SDLK_SPACE) {
            preview_paused_ = !preview_paused_;
            if (imported_) bind_pose_override_ = false;
        }
    }
}

bool CharacterStudioShell::render_gui_frame(
    ICharacterStudioTool& tool,
    float dt_seconds,
    std::chrono::steady_clock::time_point frame_begin,
    const bool cooked_before_ui) {
    CharacterToolFrameActions actions{};
    if (mcp_stdio_enabled_) {
        process_mcp_commands(tool, actions);
    }

    if (tailoring_) tailoring_->prepare_atlas(gui_,cloth_preview_);
    gui_.new_frame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    if (soma_) {
        soma_->draw(*this,tool,actions);
        if (soma_->exit) {
            soma_->close(*this);
            soma_.reset();
        }
    } else if (groom_) {
        draw_groom(tool,actions);
    } else if (tailoring_) {
        const auto result=tailoring_->draw(dt_seconds);
        if (result!=StudioTailoring::Result::editing) {
            try {
                if (result!=StudioTailoring::Result::discard)
                    apply_tailoring(tailoring_->finish(result));
                tailoring_.reset();
            } catch (const std::exception& e) { tailoring_->error=e.what(); }
        }
    } else {
    draw_top_toolbar(tool, actions);
    const ImGuiViewport* main_vp = ImGui::GetMainViewport();
    const ImGuiID dockspace_id = ImGui::DockSpaceOverViewport(0U, main_vp, ImGuiDockNodeFlags_None);
    if (!dock_layout_initialized_ && ImGui::DockBuilderGetNode(dockspace_id)) {
        ImGui::DockBuilderRemoveNode(dockspace_id);
        ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(dockspace_id, main_vp->WorkPos);
        ImGui::DockBuilderSetNodeSize(dockspace_id, main_vp->WorkSize);
        ImGuiID center = dockspace_id, bottom = 0, control = 0, properties = 0;
        const float sidebar = std::clamp(main_vp->WorkSize.x * .265f, 380.f, 580.f);
        const float timeline = ImGui::GetFrameHeight() * 2.f + ImGui::GetTextLineHeight() + 86.f;
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Down,
            std::min(.35f, timeline / std::max(1.f, main_vp->WorkSize.y)), &bottom, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Right,
            std::min(.48f, sidebar / std::max(1.f, main_vp->WorkSize.x)), &control, &center);
        ImGuiID library = 0;
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, .222f, &library, &center);
        ImGui::DockBuilderDockWindow("Project characters",library);
        ImGui::DockBuilderSplitNode(control, ImGuiDir_Down, .51F, &properties, &control);
        ImGui::DockBuilderDockWindow("Character Viewport", center);
        ImGui::DockBuilderDockWindow("Character", control);
        ImGui::DockBuilderDockWindow("Properties", properties);
        ImGui::DockBuilderDockWindow("Timeline & Output", bottom);
        ImGui::DockBuilderFinish(dockspace_id);
        dock_layout_initialized_ = true;
    }

    if (ImGui::Begin("Project characters")) motion_.library(*this,tool);
    ImGui::End();
    if (ImGui::Begin("Character")) {
        const auto panel = [&](const char* label, StudioPanel target) {
            const auto selected = !imported_ && motion_.page == StudioPanel::character &&
                active_workspace_ == CharacterStudioWorkspace::wardrobe_paint ? StudioPanel::wardrobe : motion_.page;
            const bool active = selected == target;
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, studio::accent);
            if (ImGui::Button(label)) {
                if (target == StudioPanel::wardrobe) set_workspace(CharacterStudioWorkspace::wardrobe_paint,&tool);
                else if (target == StudioPanel::character && !imported_ &&
                         active_workspace_ == CharacterStudioWorkspace::wardrobe_paint)
                    set_workspace(CharacterStudioWorkspace::anatomy_groom,&tool);
                else {
                    motion_.page = target;
                    if (target == StudioPanel::face) {
                        motion_.check_face_models();
                        focus_camera_face();
                    } else if (motion_.has_body) focus_camera_full_body();
                }
            }
            if (active) ImGui::PopStyleColor();
        };
        panel("Character", StudioPanel::character);
        ImGui::SameLine();
        panel("Face", StudioPanel::face);
        if (!imported_ || motion_.has_body) {
            ImGui::SameLine();
            panel("Wardrobe", StudioPanel::wardrobe);
        }
        ImGui::SameLine();
        panel("Animations", StudioPanel::animations);
        ImGui::Separator();
        if (motion_.generating()) {
            motion_.draw_generation(*this);
        } else if (motion_.process) {
            if (ImGui::Button("Cancel")) {
                const bool capture=motion_.capturing();
                motion_.stop();
                motion_dir_.reset();
                if (capture) motion_.check_capture_models();
                motion_.notice.clear();
            }
            ImGui::SameLine();
            ImGui::TextWrapped("%s",motion_.notice.c_str());
        }
        if (!motion_.last_error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1,.48f,.39f,1});
            ImGui::TextWrapped("%s",motion_.last_error.c_str());
            ImGui::PopStyleColor();
            if (ImGui::SmallButton("Dismiss")) motion_.last_error.clear();
        }
        if (motion_.page == StudioPanel::face) motion_.face_panel(*this);
        else if (motion_.page == StudioPanel::wardrobe) draw_gnm_wardrobe(false);
        else if (motion_.page == StudioPanel::animations) {
            if (!motion_.generating()) motion_.animations(*this);
        }
        else if (motion_.has_body) motion_.body_panel(*this,false);
        else if (imported_) draw_model_inspector();
        else tool.draw_left_panel(*this, actions);
    }
    ImGui::End();

    draw_viewport_panel(tool, actions);
    if (ImGui::Begin("Properties")) {
        if (motion_.page == StudioPanel::animations) motion_.properties(*this);
        else if (motion_.page == StudioPanel::wardrobe) draw_gnm_wardrobe(true);
        else if (motion_.page == StudioPanel::face) {
            if (motion_.has_body) motion_.body_panel(*this,true);
            if (!motion_.has_body || motion_.has_portrait) motion_.identity_panel(*this);
            ImGui::BeginDisabled(motion_.building_head());
            if (!imported_ && studio::section("Head shape")) draw_head_sliders(package_.body.face, actions);
            if ((imported_ ? !imported_->controls.empty() : !package_.morph_controls.empty()) &&
                studio::section("OpenXR facial channels", false))
                draw_morph_editor();
            ImGui::EndDisabled();
        }
        else if (motion_.has_body) motion_.body_panel(*this,true);
        else if (imported_) draw_morph_editor();
        else {
            if (!package_.morph_controls.empty() && active_workspace_ == CharacterStudioWorkspace::acting_dialogue &&
                studio::section("OpenXR facial channels", false)) {
                if (ImGui::BeginChild("##HeadWeights", ImVec2(0.F, 300.F))) draw_morph_editor();
                ImGui::EndChild();
            }
            tool.draw_right_panel(*this, actions);
            if (studio::section("Local AI settings", false)) draw_ai_status_widget(actions);
        }
    }
    ImGui::End();

    if (ImGui::Begin("Timeline & Output", nullptr, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (ImGui::Button(preview_paused_ ? "Play" : "Pause", {64,0})) {
            const auto it = std::ranges::find(preview_clips_,preview_clip(),&AnimationClip::name);
            if (preview_paused_ && it!=preview_clips_.end() && preview_time_>=it->duration_seconds) set_preview_time(0);
            preview_paused_ = !preview_paused_;
            bind_pose_override_ = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset")) {
            motion_player_ = {};
            set_preview_time(0.F);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(148);
        if (ImGui::BeginCombo("##clip", preview_matching_ ? "Motion matching" : preview_clip_name_.c_str())) {
            for (const auto& clip : preview_clips_) {
                if (clip_removed(clip.name)) continue;
                if (ImGui::Selectable(clip.name.c_str(), clip.name == preview_clip_name_)) {
                    set_preview_clip(clip.name);
                    bind_pose_override_ = false;
                }
            }
            ImGui::EndCombo();
        }
        if (!imported_ && motion_.page == StudioPanel::character) {
            ImGui::SameLine();
            tool.draw_bottom_panel(*this, actions);
        }
        draw_model_timeline();
        ImGui::Separator();
        const bool dirty = package_dirty_;
        ImGui::TextDisabled("%s%s   |   %zu vertices   %zu triangles   %zu bones   |",
            package_.identity.display_name.c_str(), dirty ? " *" : "",
            imported_ ? imported_->vertex_count : preview_mesh().vertices.size(),
            imported_ ? imported_->triangle_count : preview_mesh().indices.size() / 3U,
            active_skeleton().bones.size());
        ImGui::SameLine();
        ImGui::TextColored(status_tone_ == EditorTone::danger ? ImVec4{.88f,.24f,.12f,1} :
                           status_tone_ == EditorTone::warning ? ImVec4{.9f,.58f,.15f,1} : studio::muted,
                           "%s", status_message_.c_str());
    }
    ImGui::End();

    draw_modals(tool);
    }

    ImGui::Render();
    ImDrawData* const draw_data = ImGui::GetDrawData();

    if (actions.mark_dirty) {
        mark_package_dirty();
    }
    if (!actions.status_message.empty()) {
        set_status(actions.status_message, actions.status_tone);
    }
    bool cooked_in_actions = false;
    if (actions.rebuild_preview) {
        rebuild_preview_assets();
        preview_rebuild_requested_ = false;
        cooked_in_actions = true;
    }
    if (actions.save_package) {
        std::string err;
        static_cast<void>(save_character(err));
    }
    if (actions.cook_to_project) {
        std::string err;
        static_cast<void>(cook_to_project(err));
        cooked_in_actions = true;
    }
    if (title_dirty_state_ != package_dirty_ || title_slug_state_ != package_.identity.slug) {
        update_window_title();
    }

    if (cooked_in_actions) {
        renderer_.reset_metrics();
        ui_metrics_ = PerformanceSnapshot{};
        frame_begin = std::chrono::steady_clock::now();
    }

    FrameTimings timings{};
    if (four_views_) render_four_views();
    if (renderer_.draw_frame(timings, camera_.view_matrix(), draw_data)) {
        displayed_surface_valid_ = preview_matches_document_ && submitted_scene_revision_ != 0 &&
            preview_available_;
        if (displayed_surface_valid_) {
            displayed_camera_ = camera_;
            displayed_fov_ = renderer_.vertical_fov_degrees();
            displayed_bones_ = renderer_.skinning_active_node_count() ? preview_pose_.bone_count : 0;
            std::copy_n(preview_pose_.skin_matrices.begin(), displayed_bones_, displayed_skin_.begin());
        }
        const auto frame_end = std::chrono::steady_clock::now();
        timings.cpu_frame_ms = std::max(
            0.001,
            std::chrono::duration<double, std::milli>(frame_end - frame_begin).count());
        last_timings_ = timings;
        renderer_.record_metrics(timings);

        if (ui_metrics_.timed_frames < 8U ||
            (ui_metrics_.latest.gpu_frame_ms < 0.0 && timings.gpu_frame_ms >= 0.0) ||
            cooked_before_ui ||
            cooked_in_actions ||
            frame_end - last_metrics_update_ >= std::chrono::milliseconds(120)) {
            ui_metrics_ = renderer_.metrics_snapshot(true);
            last_metrics_update_ = frame_end;
        }
    }
    return cooked_in_actions;
}

void CharacterStudioShell::draw_top_toolbar(
    ICharacterStudioTool& tool,
    CharacterToolFrameActions& actions) {
    const auto new_character = [&] {
        if (package_dirty_) {
            pending_unsaved_action_ = PendingUnsavedAction::create_new;
            pending_switch_path_.clear();
            open_unsaved_modal_ = true;
        } else {
            copy_cstr(new_char_name_buf_.data(), new_char_name_buf_.size(), "New Character");
            copy_cstr(new_char_slug_buf_.data(), new_char_slug_buf_.size(), "new_character");
            open_new_char_modal_ = true;
        }
    };
    const auto refresh = [&] {
        refresh_project_characters();
        motion_.attach(*this);
        set_status("Found " + std::to_string(project_characters_.size()) + " character(s).", EditorTone::info);
    };
    constexpr const char* workspaces[]{"Anatomy & Groom", "Wardrobe & Paint", "Acting & Dialogue", "Cook & Verify"};
    constexpr const char* keys[]{"1","2","3","4"};
    const bool revision = motion_.pending_import(*this);
    const bool can_save = !imported_ || revision || !imported_->controls.empty();
    const auto* save_label = motion_.saves_game_model(*this) ? "Save & update game" : "Save pose";
    if (ImGui::BeginMainMenuBar()) {
        ImGui::TextDisabled("nane");
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("New character...", "Ctrl+N")) new_character();
            if (ImGui::MenuItem("Open or import...", "Ctrl+O")) choose_document(tool);
            if (ImGui::MenuItem(save_label, "Ctrl+S", false, can_save)) actions.save_package = true;
            if (ImGui::MenuItem("Refresh characters")) refresh();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Character", !imported_)) {
            if (ImGui::MenuItem(package_.gnm_head.empty() ? "Link GNM Head..." : "Replace GNM Head..."))
                choose_document(tool, true);
            if (ImGui::MenuItem("Return to generated head", nullptr, false, !package_.gnm_head.empty())) {
                package_.gnm_head.clear();
                package_.morph_controls.clear();
                set_preview_clip("idle");
                mark_package_dirty();
                request_preview_rebuild();
            }
            if (ImGui::MenuItem("Rebuild mesh and textures")) actions.rebuild_preview = true;
            if (ImGui::MenuItem("Cook & Verify")) actions.cook_to_project = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Workspace", !imported_ || motion_.has_body)) {
            if (motion_.has_body) {
                if (ImGui::MenuItem("GNM Body",keys[0],motion_.page == StudioPanel::character))
                    set_workspace(CharacterStudioWorkspace::anatomy_groom,&tool);
                if (ImGui::MenuItem("Wardrobe",keys[1],motion_.page == StudioPanel::wardrobe))
                    set_workspace(CharacterStudioWorkspace::wardrobe_paint,&tool);
            } else for (int i = 0; i < 4; ++i)
                if (ImGui::MenuItem(workspaces[i], keys[i], static_cast<int>(active_workspace_) == i))
                    set_workspace(static_cast<CharacterStudioWorkspace>(i), &tool);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Animation")) {
            if (ImGui::MenuItem("Face editor & video")) {
                motion_.page = StudioPanel::face;
                motion_.check_face_models();
                focus_camera_face();
            }
            if (ImGui::MenuItem("Animation library & Kimodo")) motion_.page = StudioPanel::animations;
            if (ImGui::MenuItem(preview_paused_ ? "Play" : "Pause", "Space")) {
                preview_paused_ = !preview_paused_;
                bind_pose_override_ = false;
            }
            if (ImGui::MenuItem("Reset time")) { motion_player_ = {}; set_preview_time(0); }
            ImGui::MenuItem("Bind pose", nullptr, &bind_pose_override_);
            ImGui::MenuItem("Skeleton", nullptr, &show_skeleton_overlay_);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Four views",nullptr,four_views_)) set_four_views(!four_views_);
            if (ImGui::MenuItem("Frame body", "F")) focus_camera_full_body();
            if (ImGui::MenuItem("Frame face", "G")) focus_camera_face();
            ImGui::Separator();
            if (ImGui::MenuItem("Studio grid", nullptr, show_grid_)) set_grid_visible(!show_grid_);
            ImGui::MenuItem("Frame statistics", nullptr, &show_statistics_);
            if (ImGui::MenuItem("Reset layout")) dock_layout_initialized_ = false;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            ImGui::TextUnformatted("Right drag    Orbit");
            ImGui::TextUnformatted("Middle drag   Pan");
            ImGui::TextUnformatted("Wheel         Zoom");
            ImGui::TextUnformatted("Ctrl + click a number to enter a value");
            ImGui::EndMenu();
        }
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 165.f);
        ImGui::TextDisabled("nane Character Studio");
        ImGui::EndMainMenuBar();
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8,4});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, studio::bar);
    const bool open = ImGui::BeginViewportSideBar("##studio-bar", ImGui::GetMainViewport(), ImGuiDir_Up,
        ImGui::GetFrameHeight() + 12.f, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (open) {
        const auto command = [&](const char* id, EditorIcon icon, const char* label, bool enabled = true) {
            const bool click = ui_kit_.icon_button(id, icon, label, EditorButtonStyle::quiet, enabled);
            ImGui::SameLine(0,2);
            return click;
        };
        if (command("new", EditorIcon::add, "New character (Ctrl+N)")) new_character();
        if (command("open", EditorIcon::folder, "Open or import (Ctrl+O)")) choose_document(tool);
        if (command("save", EditorIcon::save, save_label, can_save)) actions.save_package = true;
        ImGui::SetNextItemWidth(185);
        const auto& active_label = imported_ ? package_.identity.display_name : package_.identity.slug;
        if (ImGui::BeginCombo("##ProjectCharCombo", active_label.c_str())) {
            std::error_code cur_ec;
            const std::filesystem::path cur_canon =
                std::filesystem::weakly_canonical(character_path_, cur_ec);
            const std::filesystem::path cur_cmp =
                cur_ec ? character_path_.lexically_normal() : cur_canon;
            for (const DiscoveredCharacterEntry& entry : project_characters_) {
                std::error_code e_ec;
                const std::filesystem::path e_canon =
                    std::filesystem::weakly_canonical(entry.path, e_ec);
                const std::filesystem::path e_cmp =
                    e_ec ? entry.path.lexically_normal() : e_canon;
                const bool is_cur = (e_cmp == cur_cmp);
                if (ImGui::Selectable(entry.label.c_str(), is_cur) && !is_cur) {
                    // Loading refreshes the list. Do not keep a reference or iterate past this point.
                    const auto selected = entry.path;
                    request_open(selected, tool);
                    break;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(0,2);
        if (command("refresh", EditorIcon::refresh, "Refresh characters")) refresh();
        if (!imported_ || motion_.has_body) {
            ImGui::BeginDisabled(!tailoring_available());
            ImGui::PushStyleColor(ImGuiCol_Button,studio::accent);
            if (ImGui::Button("Tailor")) open_tailoring();
            ImGui::SameLine(0,4);
            if (ImGui::Button("Groom")) {
                try { groom_command({{"action","open"}}); }
                catch (const std::exception& e) { set_status(e.what(),EditorTone::danger); }
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SameLine(0,4);
        }
        if (!imported_) {
            int index = static_cast<int>(active_workspace_);
            ImGui::SetNextItemWidth(175);
            if (ImGui::Combo("##workspace", &index, workspaces, 4)) {
                motion_.page = StudioPanel::character;
                set_workspace(static_cast<CharacterStudioWorkspace>(index), &tool);
            }
            ImGui::SameLine(0,10);
        }
        if (command("body", EditorIcon::model, "Frame body (F)")) focus_camera_full_body();
        if (command("face", EditorIcon::camera, "Frame face (G)")) focus_camera_face();
        if (ImGui::GetWindowWidth() >= 930.f) {
            ImGui::Checkbox("Skeleton", &show_skeleton_overlay_);
            ImGui::SameLine(0,12);
            ImGui::Checkbox("Bind pose", &bind_pose_override_);
            ImGui::SameLine(0,12);
        }
        if (ImGui::GetWindowWidth() >= 960.f) {
            bool grid = show_grid_;
            if (ImGui::Checkbox("Grid", &grid)) set_grid_visible(grid);
        }
        if (!imported_ && ImGui::GetWindowWidth() >= 900.f) {
            ImGui::SameLine(ImGui::GetWindowWidth() - 149.f);
            ImGui::PushStyleColor(ImGuiCol_Button, studio::accent);
            if (ImGui::Button("Cook & Verify", {140,0})) actions.cook_to_project = true;
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();
}

void CharacterStudioShell::draw_modals(ICharacterStudioTool& tool) {
    if (open_unsaved_modal_) {
        ImGui::OpenPopup("Unsaved Character Changes");
        open_unsaved_modal_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0F, 0.0F), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal(
            "Unsaved Character Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped(
            "Character '%s' (%s) has unsaved edits. Save before continuing?",
            package_.identity.display_name.c_str(),
            package_.identity.slug.c_str());
        ImGui::Spacing();
        auto perform_pending = [&]() {
            if (pending_unsaved_action_ == PendingUnsavedAction::switch_character &&
                !pending_switch_path_.empty()) {
                std::string err;
                static_cast<void>(load_character_file(pending_switch_path_, tool, err));
            } else if (pending_unsaved_action_ == PendingUnsavedAction::close) {
                running_ = false;
            } else if (pending_unsaved_action_ == PendingUnsavedAction::create_new) {
                copy_cstr(new_char_name_buf_.data(), new_char_name_buf_.size(), "New Character");
                copy_cstr(new_char_slug_buf_.data(), new_char_slug_buf_.size(), "new_character");
                open_new_char_modal_ = true;
            }
            pending_unsaved_action_ = PendingUnsavedAction::none;
            pending_switch_path_.clear();
        };
        if (ui_kit_.action_button(
                "UnsavedSaveContinue", EditorIcon::save, "Save & Continue",
                EditorButtonStyle::primary)) {
            std::string err;
            if (save_character(err)) {
                ImGui::CloseCurrentPopup();
                perform_pending();
            }
        }
        ImGui::SameLine();
        if (ui_kit_.action_button(
                "UnsavedDiscard", EditorIcon::revert, "Discard Changes",
                EditorButtonStyle::danger)) {
            ImGui::CloseCurrentPopup();
            perform_pending();
        }
        ImGui::SameLine();
        if (ui_kit_.action_button(
                "UnsavedCancel", EditorIcon::stop, "Cancel",
                EditorButtonStyle::secondary)) {
            pending_unsaved_action_ = PendingUnsavedAction::none;
            pending_switch_path_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (open_new_char_modal_) {
        ImGui::OpenPopup("Create New Character");
        open_new_char_modal_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(460.0F, 0.0F), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal(
            "Create New Character", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::InputText("Display Name", new_char_name_buf_.data(), new_char_name_buf_.size())) {
            const std::string auto_slug = sanitize_character_slug(new_char_name_buf_.data());
            if (!auto_slug.empty()) {
                copy_cstr(new_char_slug_buf_.data(), new_char_slug_buf_.size(), auto_slug);
            }
        }
        ImGui::InputText("Slug", new_char_slug_buf_.data(), new_char_slug_buf_.size());
        ImGui::Combo("Generator",&new_generator_,"GNM Body v4\0Studio templates\0");
        if (new_generator_ == 0) {
            if (ImGui::InputInt("Body seed",&new_body_seed_,0,0)) new_body_seed_=std::max(0,new_body_seed_);
            if (ImGui::InputInt("Face seed",&new_face_seed_,0,0)) new_face_seed_=std::max(0,new_face_seed_);
            ImGui::TextDisabled("SOMA-30   /   Kimodo   /   OpenXR face");
            if (!motion_.body_ready) ImGui::TextWrapped("First use downloads the GNM models (up to 166 MB).");
        } else {
            static constexpr std::array<const char*, 2U> gender_items{"female", "male"};
            ImGui::Combo("Gender", &new_char_gender_, gender_items.data(), 2);
            ImGui::Combo("Base model", &new_char_model_, character_base_labels.data(), static_cast<int>(character_base_labels.size()));
            ImGui::Combo("Detail tier", &new_char_tier_, character_tier_labels.data(), static_cast<int>(character_tier_labels.size()));
        }
        static constexpr std::array<CharacterRole, 5U> roles{
            CharacterRole::npc,
            CharacterRole::player,
            CharacterRole::companion,
            CharacterRole::vendor,
            CharacterRole::boss,
        };
        static constexpr std::array<const char*, 5U> role_items{
            "npc", "player", "companion", "vendor", "boss"};
        if (new_generator_ != 0) ImGui::Combo("Role", &new_char_role_, role_items.data(), 5);
        ImGui::Spacing();
        if (ui_kit_.action_button(
                "CreateCharConfirm", EditorIcon::add, "Create",
                EditorButtonStyle::primary)) {
            const std::string clean_slug = sanitize_character_slug(new_char_slug_buf_.data());
            const std::string final_slug = clean_slug.empty() ? "hero" : clean_slug;
            if (new_generator_ == 0) {
                if (motion_.build_body(*this,{{"seed",new_body_seed_},{"face_seed",new_face_seed_}},
                                       final_slug,new_char_name_buf_.data())) ImGui::CloseCurrentPopup();
                else set_status(motion_.last_error,EditorTone::warning);
            } else {
                const CharacterGender g = (new_char_gender_ == 0)
                    ? CharacterGender::female
                    : CharacterGender::male;
                const CharacterRole r = roles[static_cast<std::size_t>(
                    std::clamp(new_char_role_, 0, static_cast<int>(roles.size()) - 1))];
                CharacterPackage new_pkg = make_studio_character_template(
                    final_slug, new_char_name_buf_.data(), g, r);
                new_pkg.body.base_model = static_cast<CharacterBaseModel>(new_char_model_);
                new_pkg.body.detail_tier = static_cast<CharacterDetailTier>(new_char_tier_);
                const std::filesystem::path target_path =
                    default_character_package_path(project_directory_, final_slug);
                std::error_code ec;
                if (std::filesystem::exists(target_path,ec) || ec || motion_.process ||
                    trashed_package(project_directory_,target_path.filename())) {
                    set_status("Finish pending tasks and choose a slug unused in the project and Trash.", EditorTone::warning);
                } else {
                    apply_new_character(std::move(new_pkg), target_path, tool);
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::SameLine();
        if (ui_kit_.action_button(
                "CreateCharCancel", EditorIcon::stop, "Cancel",
                EditorButtonStyle::secondary)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void CharacterStudioShell::draw_guides(ImVec2 lo,ImVec2 hi,bool hovered) {
    auto& state=*groom_;
    if (!state.overlay || !state.result) return;
    const auto& sim=*state.result;
    auto& list=*ImGui::GetWindowDrawList();
    const auto mouse=ImGui::GetIO().MousePos;
    const bool picking=hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    float best=64.F;
    int found=-1,layer=-1;
    const auto draw=[&](const hair::Guide& line,bool selected) {
        if (state.solo && int(line.layer)!=state.selected) return;
        const auto& region=state.design.layers[line.layer];
        const auto root=sim.model(line.root.point);
        const auto view=camera_.position()-root;
        const bool back=glm::dot(view,line.root.normal)<-.08F*glm::length(view);
        if (line.type==hair::Guide::Type::lock && back && !selected) return;
        const bool scalp=region.zone==hair::Zone::scalp;
        const auto color=selected?IM_COL32(255,201,75,255):
            int(line.layer)!=state.selected?IM_COL32(221,234,255,62):
            !scalp?IM_COL32(110,231,199,178):
            line.type==hair::Guide::Type::lock?IM_COL32(98,207,234,119):IM_COL32(255,163,113,204);
        const bool show=selected || line.type!=hair::Guide::Type::lock || line.id%(scalp?5:2)==0;
        if (!show && !picking) return;
        std::optional<ImVec2> previous;
        for (auto p:line.points) {
            // Long guides can run around the crown to the far side. Cull the
            // portion behind the head, independent of the root orientation.
            const auto origin=(p-sim.center)/sim.radii;
            const auto eye=(camera_.position()-sim.origin)/sim.mm;
            const auto dir=hair::unit((eye-p)/sim.radii);
            const auto nearest=origin-dir*std::min(0.F,glm::dot(origin,dir));
            if (scalp && glm::dot(origin,dir)<0 && glm::dot(nearest,nearest)<.88F) {
                previous.reset();
                continue;
            }
            const auto q=project_world_to_screen(sim.model(p),camera_,renderer_.vertical_fov_degrees(),lo,hi);
            if (q && previous) {
                if (show) list.AddLine(*previous,*q,color,selected?2.4F:1.F);
                if (picking) {
                    const glm::vec2 delta(q->x-previous->x,q->y-previous->y);
                    const glm::vec2 click(mouse.x-previous->x,mouse.y-previous->y);
                    const auto residual=click-delta*glm::clamp(glm::dot(click,delta)/
                        std::max(.0001F,glm::dot(delta,delta)),0.F,1.F);
                    const float dist=glm::dot(residual,residual);
                    if (dist<best) { best=dist; found=int(line.id); layer=int(line.layer); }
                }
            }
            if (q && selected) list.AddCircleFilled(*q,2.9F,color);
            previous=q;
        }
    };
    list.PushClipRect(lo,hi,true);
    const hair::Guide* active=nullptr;
    for (const auto& line:sim.guides) {
        if (int(line.layer)==state.selected && int(line.id)==state.guide) active=&line;
        else draw(line,false);
    }
    if (active) draw(*active,true);
    list.PopClipRect();
    if (found>=0) {
        state.selected=layer;
        state.guide=found;
        state.adjustment={};
    }
}

void CharacterStudioShell::draw_viewport_panel(
    ICharacterStudioTool& tool,
    CharacterToolFrameActions& actions) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    const bool visible = ImGui::Begin(soma_ ? "##SomaViewport" : groom_ ? "##GroomViewport" : "Character Viewport", nullptr,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        (soma_ || groom_ ? ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoMove : 0));
    ImGui::PopStyleVar();
    if (!visible || ImGui::GetContentRegionAvail().y < 64 || ImGui::GetContentRegionAvail().x < 64) {
        ImGui::End();
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const std::uint32_t vp_w = std::max(static_cast<std::uint32_t>(avail.x), 64U);
    const std::uint32_t vp_h = std::max(static_cast<std::uint32_t>(avail.y), 64U);
    const RenderExtent current_ext = renderer_.editor_viewport_extent();
    if (current_ext.width != vp_w || current_ext.height != vp_h) {
        if (renderer_.prepare_editor_viewport(RenderExtent{vp_w, vp_h})) {
            synchronize_renderer_textures();
        }
    }

    if (viewport_texture_ != 0) {
        ImGui::Image(
            viewport_texture_,
            ImVec2(static_cast<float>(vp_w), static_cast<float>(vp_h)),
            ImVec2(0.0F, 0.0F),
            ImVec2(1.0F, 1.0F));
    }

    const ImVec2 img_min = ImGui::GetItemRectMin();
    const ImVec2 img_max = ImGui::GetItemRectMax();
    const auto vp_origin=ImGui::GetMainViewport()->Pos;
    groom_capture_.min=ImVec2(img_min.x-vp_origin.x,img_min.y-vp_origin.y);
    groom_capture_.max=ImVec2(img_max.x-vp_origin.x,img_max.y-vp_origin.y);
    if (groom_capture_.busy && !groom_capture_.panel) {
        if (groom_) draw_guides(img_min,img_max,false);
        ImGui::End();
        return;
    }
    const bool over_image = ImGui::IsItemHovered();
    if (four_views_) {
        draw_four_views(img_min,img_max);
        ImGui::End();
        return;
    }
    const ImVec2 controls{img_min.x + 8.f, img_min.y + 7.f};
    ImGui::SetCursorScreenPos(controls);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.028f,.028f,.028f,.78f});
    if (ImGui::SmallButton("Perspective")) focus_camera_full_body();
    const auto view = [&](const char* label, float yaw, float pitch) {
        ImGui::SameLine(0,1);
        if (ImGui::SmallButton(label)) {
            orbit_azimuth_ = yaw;
            orbit_elevation_ = pitch;
            update_orbit_camera();
        }
    };
    view("Front", 0, 0);
    view("Side", 1.5707963f, 0);
    view("High", 0, 1.35f);
    ImGui::SameLine(0,1);
    if (ImGui::SmallButton("Face")) focus_camera_face();
    ImGui::SameLine(0,6);
    if (!groom_ && ImGui::SmallButton("2 x 2")) set_four_views(true);
    const auto end_controls = ImGui::GetItemRectMax();
    ImGui::PopStyleColor();
    const bool hovered = over_image && !ImGui::IsMouseHoveringRect(controls, end_controls);
    const ImGuiIO& io = ImGui::GetIO();
    // Brush coordinates refer to the authored surface. Keep distance LOD for browsing.
    const bool use_distance_lod = !(preview_brush_visible_ && (hovered || left_mouse_dragging_tool_));
    auto visibility = renderer_.visibility_settings();
    if (visibility.lod != use_distance_lod) {
        visibility.lod = use_distance_lod;
        renderer_.set_visibility_settings(visibility);
    }

    if (hovered) {
        if (std::abs(io.MouseWheel) > 0.001F) {
            orbit_distance_ *= std::pow(0.88F, io.MouseWheel);
            update_orbit_camera();
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0F)) {
            orbit_azimuth_ -= io.MouseDelta.x * 0.009F;
            orbit_elevation_ += io.MouseDelta.y * 0.008F;
            update_orbit_camera();
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0F)) {
            const float pan_scale = orbit_distance_ * 0.0018F;
            orbit_target_ -= camera_.right() * (io.MouseDelta.x * pan_scale);
            orbit_target_ += camera_.up() * (io.MouseDelta.y * pan_scale);
            update_orbit_camera();
        }
    }

    if (groom_) {
        draw_guides(img_min,img_max,hovered);
        ImGui::End();
        return;
    }
    if (soma_) {
        soma_->overlay(*this,img_min,img_max,hovered);
        ImGui::End();
        return;
    }

    ViewportInteractionContext vp_ctx{};
    vp_ctx.hovered = hovered;
    vp_ctx.shift_down = io.KeyShift;
    vp_ctx.ctrl_down = io.KeyCtrl;

    const auto current_skin = renderer_.skinning_active_node_count() ?
        preview_pose_.active_skin_matrices() : std::span<const glm::mat4>{};
    if (!imported_ && hovered && displayed_surface_valid_ && preview_matches_document_ && !preview_rebuild_requested_) {
        const auto ray = compute_viewport_ray(
            io.MousePos, img_min, img_max, displayed_camera_, displayed_fov_);
        if (ray) {
            vp_ctx.ray_origin = ray->origin;
            vp_ctx.ray_direction = ray->direction;
            vp_ctx.hit = preview_surface_.pick(ray->origin, ray->direction,
                std::span(displayed_skin_).first(displayed_bones_));
        }
        vp_ctx.left_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (vp_ctx.left_clicked) {
            left_mouse_dragging_tool_ = true;
        }
        vp_ctx.left_down = left_mouse_dragging_tool_ && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }

    if (left_mouse_dragging_tool_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        vp_ctx.left_released = true;
        left_mouse_dragging_tool_ = false;
    }

    if (vp_ctx.left_clicked || vp_ctx.left_down || vp_ctx.left_released) {
        tool.handle_viewport_interaction(*this, vp_ctx, actions);
    }

    ImDrawList* const dl = ImGui::GetWindowDrawList();
    brush_preview_.draw_pending([&](const CharacterSurfaceAnchor& anchor) {
        const glm::vec3 point = anchor.position(current_skin);
        if (const auto screen = project_world_to_screen(point, camera_, renderer_.vertical_fov_degrees(), img_min, img_max))
            dl->AddCircleFilled(*screen, 2.5F, IM_COL32(255, 200, 70, 210));
    });
    const bool paint_skin = vp_ctx.hit && preview_skin_radius_m_ > 0.0F &&
        (preview_skin_only_ || vp_ctx.hit->visible.target == CharacterPaintTarget::skin);
    if (vp_ctx.hit && preview_brush_visible_ && preview_brush_radius_ > 0.0F && (!paint_skin || vp_ctx.hit->paintable_skin)) {
        const glm::vec3 p = vp_ctx.hit->anchor.position(current_skin);
        const auto s_center = project_world_to_screen(
            p, camera_, renderer_.vertical_fov_degrees(), img_min, img_max);
        if (s_center) {
            const float radius = paint_skin ? preview_skin_radius_m_ : preview_brush_radius_;
            const float depth = glm::dot(p - camera_.position(), camera_.forward());
            const float focal_px = static_cast<float>(vp_h) * 0.5F /
                std::tan(glm::radians(renderer_.vertical_fov_degrees()) * 0.5F);
            const float px_radius = std::clamp(radius * focal_px / std::max(depth, 0.01F), 1.0F, float(vp_h));
            dl->AddCircle(*s_center, px_radius, IM_COL32(255, 200, 70, 220), 24, 1.8F);
        }
    }

    const auto& bones = active_skeleton().bones;
    if (show_skeleton_overlay_ && preview_pose_.bone_count == bones.size()) {
        for (std::size_t bi = 0U; bi < bones.size(); ++bi) {
            if (bones[bi].name.starts_with("morph:")) continue;
            const glm::vec3 joint(preview_pose_.model_space[bi][3]);
            const auto sp = project_world_to_screen(
                joint, camera_, renderer_.vertical_fov_degrees(), img_min, img_max);
            if (!sp) {
                continue;
            }
            const bool is_face = bi >= character_body_bone_count;
            const auto center = std::abs(joint.x) < .035f;
            const ImU32 col = is_face || center ? IM_COL32(252,156,44,245) :
                                joint.x > 0 ? IM_COL32(242,77,46,245) : IM_COL32(48,157,240,245);
            const std::int32_t parent = bones[bi].parent_index;
            if (parent >= 0 && static_cast<std::uint32_t>(parent) < preview_pose_.bone_count) {
                const glm::vec3 p_joint(preview_pose_.model_space[static_cast<std::size_t>(parent)][3]);
                if (const auto sp_parent = project_world_to_screen(
                        p_joint, camera_, renderer_.vertical_fov_degrees(), img_min, img_max)) {
                    dl->AddLine(*sp_parent, *sp, IM_COL32(3,3,3,235), 3.2F);
                    dl->AddLine(*sp_parent, *sp, col, 1.3F);
                }
            }
            dl->AddCircleFilled(*sp, is_face ? 3.F : 4.6F, IM_COL32(3,3,3,235));
            dl->AddCircleFilled(*sp, is_face ? 1.8F : 3.F, col);
        }
    }

    char hud_buf[256]{};
    const double vp_fps = ui_metrics_.one_second_average_fps > 0.0
        ? ui_metrics_.one_second_average_fps
        : (ui_metrics_.instantaneous_fps > 0.0
               ? ui_metrics_.instantaneous_fps
               : (last_timings_.cpu_frame_ms > 0.0 ? (1000.0 / last_timings_.cpu_frame_ms) : 0.0));
    const double cpu_ms = vp_fps > 0.0
        ? (1000.0 / vp_fps)
        : (ui_metrics_.latest.cpu_frame_ms >= 0.0
               ? ui_metrics_.latest.cpu_frame_ms
               : (last_timings_.cpu_frame_ms > 0.0 ? last_timings_.cpu_frame_ms : 0.0));
    const double gpu_ms = ui_metrics_.latest.gpu_frame_ms;
    if (gpu_ms >= 0.0) {
        std::snprintf(
            hud_buf, sizeof(hud_buf),
            "%.0f FPS | CPU %.2f ms | GPU %.2f ms | %llu drawn tris / %zu bones%s%s",
            vp_fps,
            cpu_ms,
            gpu_ms,
            static_cast<unsigned long long>(renderer_.visibility_statistics().triangles),
            bones.size(),
            vp_ctx.hit ? " | Hit: " : "",
            vp_ctx.hit ? to_token(vp_ctx.hit->visible.target).data() : "");
    } else {
        std::snprintf(
            hud_buf, sizeof(hud_buf),
            "%.0f FPS | CPU %.2f ms | %llu drawn tris / %zu bones%s%s",
            vp_fps,
            cpu_ms,
            static_cast<unsigned long long>(renderer_.visibility_statistics().triangles),
            bones.size(),
            vp_ctx.hit ? " | Hit: " : "",
            vp_ctx.hit ? to_token(vp_ctx.hit->visible.target).data() : "");
    }
    const ImVec2 origin{img_min.x + 38, img_max.y - 39};
    const auto axis = [&](glm::vec3 unit, const char* label, ImVec4 color) {
        const float u = glm::dot(camera_.right(), unit), v = -glm::dot(camera_.up(), unit);
        const auto ink = ImGui::GetColorU32(color);
        dl->AddLine(origin, {origin.x+u*21,origin.y+v*21}, ink, 1.5F);
        if (u*u+v*v > .04f) dl->AddText({origin.x+u*29-4,origin.y+v*29-8},ink,label);
    };
    axis({1,0,0}, "X", {.95f,.22f,.15f,1});
    axis({0,1,0}, "Y", {.46f,.78f,.15f,1});
    axis({0,0,1}, "Z", {.18f,.48f,.95f,1});
    if (show_grid_) dl->AddText({img_max.x - 120,img_max.y - 26},ImGui::GetColorU32(ImGuiCol_Text),
                                stage_ready_ ? "Grid   10 cm / 1 m" : "Grid   25 cm / 1 m");
    if (show_statistics_)
        dl->AddText({img_min.x + 10, img_min.y + 40}, ImGui::GetColorU32(ImGuiCol_Text), hud_buf);
    ImGui::End();
}

void CharacterStudioShell::draw_ai_status_widget(CharacterToolFrameActions& /*actions*/) {

    if (ollama_status_.reachable) {
        ui_kit_.badge(
            ("Ollama Online: " + ollama_.model).c_str(),
            EditorTone::success);
    } else {
        ui_kit_.badge("Offline Deterministic AI", EditorTone::info);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Probe Ollama")) {
        trigger_ollama_probe_async();
    }
    if (!ollama_status_.available_models.empty()) {
        if (ImGui::BeginCombo("Model", ollama_.model.c_str())) {
            for (const std::string& m : ollama_status_.available_models) {
                const bool selected = (m == ollama_.model);
                if (ImGui::Selectable(m.c_str(), selected)) {
                    ollama_.model = m;
                }
            }
            ImGui::EndCombo();
        }
    }
}

void CharacterStudioShell::start_mcp_reader() {
    mcp_reader_thread_ = std::jthread([this](std::stop_token st) {
        std::string line;
        while (!st.stop_requested() && std::getline(std::cin, line)) {
            if (st.stop_requested()) break;
            if (line.empty()) {
                continue;
            }
            std::lock_guard<std::mutex> lock(mcp_mutex_);
            mcp_queue_.push_back(PendingMcpCommand{std::move(line)});
        }
    });
}

void CharacterStudioShell::stop_mcp_reader() noexcept {
    mcp_reader_thread_.request_stop();
    if (mcp_reader_thread_.joinable()) {
#ifdef _WIN32
        // The reader may start its blocking read just after checking the stop
        // token. Retry cancellation until the thread leaves the read loop.
        const auto thread = mcp_reader_thread_.native_handle();
        while (WaitForSingleObject(thread, 10) == WAIT_TIMEOUT)
            CancelSynchronousIo(thread);
#endif
        mcp_reader_thread_.join();
    }
}

void CharacterStudioShell::process_mcp_commands(
    ICharacterStudioTool& tool,
    CharacterToolFrameActions& actions) {
    std::deque<PendingMcpCommand> batch;
    {
        std::lock_guard<std::mutex> lock(mcp_mutex_);
        batch.swap(mcp_queue_);
    }
    for (const PendingMcpCommand& cmd : batch) {
        Json req;
        try {
            req = Json::parse(cmd.raw_line);
        } catch (const std::exception& ex) {
            write_mcp_response(Json{
                {"jsonrpc", "2.0"},
                {"id", nullptr},
                {"error", {{"code", -32700}, {"message", ex.what()}}},
            });
            continue;
        }
        const Json id = req.contains("id") ? req["id"] : Json(nullptr);
        const std::string method = req.value("method", std::string{});
        const Json params = req.contains("params") ? req["params"] : Json::object();

        const bool is_tools_call = (method == "tools/call");
        const auto send_ok = [&](Json result) {
            if (!id.is_null()) {
                // Keep native fields for existing clients. Standard MCP clients read text blocks.
                if (is_tools_call) {
                    const auto body = result.dump();
                    if (!result.is_object()) result = Json::object();
                    result["content"] = Json::array({{{"type", "text"}, {"text", body}}});
                }
                write_mcp_response(Json{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"result", std::move(result)},
                });
            }
        };
        const auto send_err = [&](int code, const std::string& msg) {
            if (!id.is_null()) {
                write_mcp_response(Json{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"error", {{"code", code}, {"message", msg}}},
                });
            }
        };

        if (method == "notifications/initialized") continue;
        if (method == "ping") {
            send_ok(Json::object());
            continue;
        }
        if (is_tools_call && (!params.is_object() || !params.contains("name") || !params["name"].is_string() ||
                              (params.contains("arguments") && !params["arguments"].is_object()))) {
            send_err(-32602, "Expected a tool name and an object for arguments.");
            continue;
        }
        const std::string call_name = is_tools_call
            ? params.value("name", std::string{})
            : method;
        const Json call_args = is_tools_call ? params.value("arguments", Json::object()) : params;

        if (method == "initialize") {
            send_ok(Json{
                {"protocolVersion", "2024-11-05"},
                {"serverInfo", {
                    {"name", "nane_character_studio"},
                    {"version", "1.0.0"},
                }},
                {"capabilities", {{"tools", Json::object()}}},
            });
        } else if (method == "tools/list") {
            const Json clip_name_schema = {
                {"type","object"}, {"properties", {{"name", {{"type","string"}}}}}, {"required", {"name"}}};
            const Json gemx_backend={{"type","string"},{"enum",{"auto","cpu","directml","cuda"}}};
            Json tools = Json::array({
                {{"name", "get_character_summary"}, {"description", "Inspect current character metadata & stats"}},
                StudioSoma::tool_schema(),
                groom_schema(),
                {{"name","tailoring"},{"description","Fit cloth on a template or GNM Body. Actions include open, pattern, recut, measure, footwear, fabric, step, grab, pin, pose, weights, learn, capture, refine, remove_capture, fit, bake, remove, cancel, state. Use fabric to set a preset or properties on the current cut (optional panel index). Thickness, lining, fill and quilt pitch in metres, ease as a fraction. Use pose with drape and steps for Bind, Sitting, Arms up, Step, Squat or an animation clip and time. Paint a bone at point via Set/Add/Erase/Smooth or learn weights from a drape. Capture settled cloth to keep pose shapes and lower layers. Use pose with drape=false and corrected=true to inspect them. Use refine at an intermediate blend to project a corrected drape or remove_capture with a sample index. Bake options for GNM Body include full_body, pose_clips and include_clip for the selected animation. Use material for GNM tint or fabric, slot 0 upper, 1 lower, 2 outer, 3 footwear, 4 headwear, 5 gloves, 6 neckwear. Use measure with dimensions in mm on the 178 cm block. Use footwear with a footwear object for lacing (0 none, 1 cross, 2 bars), pairs, spread, reach, eyelet, cord, tie, lace, metal, tread (0 smooth, 1 chevron, 2 blocks), rows, depth, gap, bevel, rubber, cuff, welt, compact. For formed items use drape=false."},
                  {"inputSchema",{{"type","object"},{"properties",{{"action",{{"type","string"}}},
                    {"fabric",{{"type","string"}}},{"tint",{{"type","array"},{"minItems",3},{"maxItems",3}}},
                    {"panel",{{"type","integer"},{"minimum",0}}},{"surface",{{"type","boolean"}}},
                    {"sample",{{"type","integer"},{"minimum",0}}},{"corrected",{{"type","boolean"}}},
                    {"full_body",{{"type","boolean"}}},{"pose_clips",{{"type","boolean"}}},
                    {"focus",{{"type","array"},{"minItems",3},{"maxItems",3}}},
                    {"thickness",{{"type","number"}}},{"lining",{{"type","number"}}},{"fill",{{"type","number"}}},
                    {"ease",{{"type","number"}}},{"length_ease",{{"type","number"}}},{"quilt",{{"type","number"}}},
                    {"softness",{{"type","number"}}},{"crease",{{"type","number"}}},
                    {"stretch",{{"type","number"}}},{"weft",{{"type","number"}}},{"bend",{{"type","number"}}},
                    {"density",{{"type","number"}}},{"damping",{{"type","number"}}},{"recovery",{{"type","number"}}},
                    {"wireframe",{{"type","boolean"}}},{"dimensions",{{"type","object"}}},{"footwear",{{"type","object"}}},
                    {"style",{{"type","string"}}},{"slot",{{"type","integer"}}},{"steps",{{"type","integer"}}},
                    {"pose",{{"type","string"}}},{"blend",{{"type","number"}}},{"drape",{{"type","boolean"}}},
                    {"clip",{{"type","string"}}},{"time",{{"type","number"}}},
                    {"arm_spread",{{"type","number"},{"minimum",0},{"maximum",30}}},
                    {"grade",{{"type","boolean"}}},{"heat",{{"type","boolean"}}},{"thickness_map",{{"type","boolean"}}},
                    {"bone",{{"type",{"integer","string"}}}},{"mode",{{"type","string"}}},
                    {"strength",{{"type","number"}}},{"reset",{{"type","boolean"}}},{"check",{{"type","boolean"}}},
                    {"yaw",{{"type","number"}}},{"pitch",{{"type","number"}}},{"zoom",{{"type","number"}}},
                    {"pattern",{{"type","object"}}},{"point",{{"type","integer"}}},{"target",{{"type",{"array","number"}}}},{"radius",{{"type","number"}}}}},
                    {"required",{"action"}}}}},
                {{"name", "list_project_characters"}, {"description", "List editable and skinned project characters"}},
                {{"name","delete_character"},{"description","Move the saved active character to Trash. Pass its exact active_character path to confirm. Shared game models are only hidden."},
                 {"inputSchema",{{"type","object"},{"properties",{{"path",{{"type","string"}}}}},{"required",{"path"}}}}},
                {{"name","restore_character"},{"description","Restore a character by its exact path from list_project_characters.trash."},
                 {"inputSchema",{{"type","object"},{"properties",{{"path",{{"type","string"}}}}},{"required",{"path"}}}}},
                {{"name", "animation_state"}, {"description", "Current character clips, publication, rig comparison, viewport and pending task"}},
                {{"name","fit_target"},{"description","On a saved target rig, compare a source wardrobe or stage a fitted preview. Set inspect=false to preview, poll animation_state and save_character to publish. Paths are absolute or relative to project assets. Calibrated mode needs a matching reference cut. Bones mode fits joints independently. sections maps source names to destination names."},
                 {"inputSchema",{{"type","object"},{"properties",{
                    {"source",{{"type","string"}}},{"reference",{{"type","string"}}},
                    {"mode",{{"enum",{"calibrated","bones"}}}},{"sections",{{"type","object"}}},
                    {"source_materials",{{"type","boolean"}}},{"keep_weights",{{"type","boolean"}}},
                    {"fold_poses",{{"type","array"},{"maxItems",8},
                        {"description","Optional cloth weight adjustment on the target rig. Supply each label and skin object keyed by bone name, with 12 row-major skin matrix values per bone. [] clears saved poses."},
                        {"items",{{"type","object"},{"required",{"label","skin"}},
                            {"properties",{{"label",{{"type","string"}}},{"skin",{{"type","object"}}}}}}}}},
                    {"inspect",{{"type","boolean"}}},{"reset",{{"type","boolean"}}}}}}}},
                {{"name", "setup_face_models"}, {"description", "Install or verify the local Google face models"}},
                {{"name", "edit_gnm_identity"}, {"description", "Edit the current GNM identity. Offsets use head 0-169, eyes 170-172 and teeth 173-252. Poll animation_state."},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"seed",{{"type","integer"},{"minimum",0},{"maximum",2147483647}}},
                    {"blend",{{"type","number"},{"minimum",0},{"maximum",1}}},
                    {"index",{{"type","integer"},{"minimum",0},{"maximum",252}}},
                    {"offset",{{"type","number"},{"minimum",-3},{"maximum",3}}},
                    {"reset",{{"type","boolean"}}}}}}}},
                {{"name", "restore_original_head"}, {"description", "Preview the imported body with its original head. Save to keep the change."}},
                {{"name", "create_gnm_head"}, {"description", "Create a GNM head from a portrait or video frame. Imported bodies can also use a saved head.naneasset.json."},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"path",{{"type","string"}}},{"neutral_seconds",{{"type","number"},{"minimum",0}}},
                    {"seed",{{"type","integer"},{"minimum",0},{"maximum",2147483647}}},
                    {"photo_color",{{"type","boolean"}}}}}}}},
                {{"name", "import_face_video"}, {"description", "Create a facial performance from local video. Poll animation_state."},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"path",{{"type","string"}}},{"name",{{"type","string"}}},
                    {"neutral_seconds",{{"type","number"},{"minimum",0}}},
                    {"gain",{{"type","number"},{"minimum",.25},{"maximum",2}}}}},
                    {"required",{"path"}}}}},
                {{"name", "preview_animation"}, {"description", "Preview a named project clip"}, {"inputSchema", clip_name_schema}},
                {{"name","cancel_gemx"},{"description","Cancel an active GEM-X job. Keep installed models and completed takes."}},
                {{"name","setup_gemx"},{"description","Install and verify GEM-X locally. Poll animation_state."},
                    {"inputSchema",{{"type","object"},{"properties",{{"backend",gemx_backend}}}}}},
                {{"name","capture_gemx"},{"description","Capture one performer from a local video to SOMA-77. Installs missing models. Times in seconds, length 0 uses up to 60 s. Poll animation_state until idle. Opens SOMA unless edit=false."},
                    {"inputSchema",{{"type","object"},{"properties",{
                        {"source",{{"type","string"}}},{"name",{{"type","string"}}},{"backend",gemx_backend},
                        {"start",{{"type","number"},{"minimum",0}}},{"duration",{{"type","number"},{"minimum",0},{"maximum",60}}},
                        {"camera",{{"type","string"},{"enum",{"static","background"}}}},{"edit",{{"type","boolean"}}}}},
                        {"required",{"source"}}}}},
                {{"name","import_soma"},{"description","Import a SOMA-30 or SOMA-77 NPZ take. Poll animation_state until ready."},
                    {"inputSchema",{{"type","object"},{"properties",{{"source",{{"type","string"}}},{"name",{{"type","string"}}}}},{"required",{"source"}}}}},
                {{"name", "export_soma"}, {"description", "Export selected SOMA take as NPZ. Poll animation_state for soma_output."}},
                {{"name", "remove_animation"}, {"description", "Remove a clip from this character's list, keeping source files"},
                 {"inputSchema", clip_name_schema}},
                {{"name", "restore_animation"}, {"description", "Restore a named clip from removed_clips"}, {"inputSchema", clip_name_schema}},
                {{"name", "set_viewport_layout"}, {"description", "Select one or four synchronized views"}},
                {{"name", "generate_take"}, {"description", "Generate a local Kimodo SOMA take. Poll animation_state until busy is false and check error."},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"name",{{"type","string"}}}, {"prompt",{{"type","string"},{"minLength",1}}},
                    {"model",{{"type","string"},{"enum",{"rp","seed"}}}}, {"seed",{{"type","integer"}}},
                    {"frames",{{"type","integer"},{"minimum",30},{"maximum",300}}},
                    {"steps",{{"type","integer"},{"minimum",1},{"maximum",200}}}}},
                    {"required",{"prompt"}}}}},
                {{"name", "layer_face"}, {"description", "Layer a saved face take by name on the selected GNM Body motion"}},
                {{"name", "import_blend"}, {"description", "Import a Human Generator character into the project"}},
                {{"name", "refresh_blend"}, {"description", "Reload the linked armature from Blender"}},
                {{"name", "undo_blend"}, {"description", "Return to the previous character revision"}},
                {{"name", "export_cascadeur"}, {"description", "Save selected motion and skinned character to FBX"}},
                {{"name", "pull_cascadeur"}, {"description", "Import the current edit.casc scene as a separate clip"}},
                {{"name", "import_cascadeur"}, {"description", "Load edited FBX as a new take"}},
                {{"name", "save_take"}, {"description", "Save a new clip with optional trimming, speed, loop and in_place"}},
                {{"name", "load_character"}, {"description", "Open a source package, .nanestudio archive or logical characters/<slug>/<slug>.naneasset.json. For Dev V2 use new_character and save_character. Never write loose files in assets/."},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"path",{{"type","string"}}}, {"slug",{{"type","string"}}}, {"discard_changes",{{"type","boolean"}}}}}}}},
                {{"name", "new_character"}, {"description", "Create GNM Body by default, or specify a Studio base_model"}},
                {{"name", "edit_gnm_body"}, {"description", "Preview updated GNM Body params, then save_character"}},
                {{"name", "set_workspace_tab"}, {"description", "Switch active workspace (gen|outfit|act|cook)"}},
                {{"name", "save_character"}, {"description", "Save the editable character. Dev V2 publishes through VFS and preserves GNM history in .nanestudio. game_model is a logical path, never unpack into assets/."}},
                {{"name", "set_morph"}, {"description", "Pin an imported morph, or release it with null"},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"name", {{"type","string"}}},
                    {"value", {{"type",{"number","null"}}, {"minimum",-1}, {"maximum",1}}}}},
                    {"required",{"name","value"}}}}},
                {{"name", "edit_brush_history"}, {"description", "Undo, redo or clear the sculpt or paint layer"},
                 {"inputSchema", {{"type","object"}, {"properties",{
                    {"layer", {{"type","string"}, {"enum",{"sculpt","paint"}}}},
                    {"action", {{"type","string"}, {"enum",{"undo","redo","clear"}}}}}},
                    {"required",{"layer","action"}}}}},
                {{"name", "cook_character"}, {"description", "Cook and verify package into project assets/"}},
                {{"name", "request_quit"}, {"description", "Close studio cleanly"},
                 {"inputSchema", {{"type","object"}, {"properties",{{"discard_changes",{{"type","boolean"}}}}}}}},
                {{"name", "ai_generate_body"}, {"description", "Generate body proportions, face & skin via AI"}},
                {{"name", "ai_generate_outfit"}, {"description", "Generate wardrobe & materials via AI"}},
                {{"name", "ai_generate_acting"}, {"description", "Generate locomotion temperament, voice & dialogue via AI"}},
                {{"name", "ai_generate_full_character"}, {"description", "Generate full character spec via AI"}},
            });
            for (auto& item : tools)
                if (!item.contains("inputSchema"))
                    item["inputSchema"] = {{"type", "object"}, {"properties", Json::object()}};
            send_ok({{"tools", std::move(tools)}});
        } else if (call_name=="groom") {
            try { send_ok(groom_command(call_args)); }
            catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (groom_ && call_name!="get_character_summary" && call_name!="animation_state" &&
                   !(call_name=="request_quit" && call_args.contains("discard_changes") && call_args.at("discard_changes")==true)) {
            send_err(-32000,"Bake or cancel the open groom first.");
        } else if (call_name=="soma_animation") {
            try { send_ok(soma_command(call_args)); }
            catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (soma_ && call_name!="get_character_summary" && call_name!="animation_state" &&
                   !(call_name=="request_quit" && (!soma_->dirty() || (call_args.contains("discard_changes") && call_args.at("discard_changes")==true)))) {
            send_err(-32000,"Close the SOMA animation editor first.");
        } else if (call_name=="tailoring") {
            try { send_ok(tailoring_command(call_args)); }
            catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (tailoring_ && call_name!="get_character_summary" && call_name!="animation_state" &&
                   !(call_name=="request_quit" && call_args.contains("discard_changes") && call_args.at("discard_changes")==true)) {
            send_err(-32000,"Bake or cancel the open pattern first.");
        } else if (package_dirty_ &&
                   (call_name == "load_character" || call_name == "new_character" || call_name == "request_quit") &&
                   (!call_args.contains("discard_changes") || call_args["discard_changes"] != true)) {
            send_err(-32000, "Save the document or specify discard_changes before leaving this model.");
        } else if (call_name == "refresh_blend" || call_name == "undo_blend") {
            if (motion_.process || package_dirty_) { send_err(-32000,"Finish editing the active model first."); continue; }
            try {
                if (call_name == "refresh_blend") motion_.refresh_blend(*this);
                else motion_.undo_blend(*this,tool);
                if (!motion_.last_error.empty()) send_err(-32000,motion_.last_error);
                else send_ok(motion_.summary(*this));
            } catch (const std::exception& e) { send_err(-32000,e.what()); }
        } else if (call_name == "fit_target") {
            try {
                if (motion_.fit_target(*this,call_args)) send_ok(motion_.summary(*this));
                else send_err(-32000,motion_.last_error);
            } catch (const std::exception& e) {send_err(-32000,e.what());}
        } else if (call_name == "animation_state") {
            motion_.refresh_publication(*this);
            send_ok(motion_.summary(*this));
        } else if (call_name == "set_viewport_layout") {
            set_four_views(call_args.contains("layout") && call_args["layout"] == 4);
            send_ok(motion_.summary(*this));
        } else if (call_name=="cancel_gemx") {
            if (motion_.capturing()) {
                motion_.stop();
                motion_dir_.reset();
                motion_.check_capture_models();
                motion_.notice="GEM-X cancelled";
                send_ok(motion_.summary(*this));
            } else send_err(-32000,"No active GEM-X job.");
        } else if (motion_.process && call_name != "request_quit" && call_name != "get_character_summary") {
            send_err(-32000,"Animation worker busy");
        } else if (call_name == "restore_original_head") {
            try {
                motion_.restore_import(*this);
                send_ok(motion_.summary(*this));
            } catch (const std::exception& e) { send_err(-32000,e.what()); }
        } else if (call_name == "edit_gnm_identity") {
            try {
                if (motion_.edit_identity(*this,call_args)) send_ok(motion_.summary(*this));
                else send_err(-32000, motion_.last_error);
            } catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (call_name == "setup_face_models" || call_name == "create_gnm_head" || call_name == "import_face_video") {
            try {
                Json job = {{"action","face_setup"}};
                if (call_name == "create_gnm_head") {
                    job = {{"action","face_head"},{"source",call_args.value("path",std::string{})},
                           {"photo_color",call_args.value("photo_color",true)},
                           {"neutral_seconds",call_args.value("neutral_seconds",0.f)}};
                    if (call_args.contains("seed")) { job["seed"]=call_args.at("seed"); job["blend"]=1.f; }
                } else if (call_name == "import_face_video") {
                    job = {{"action","face_video"},{"source",call_args.at("path").get<std::string>()},
                           {"name",call_args.value("name",std::string{"face_take"})},
                           {"gain",call_args.value("gain",1.f)},{"neutral_seconds",call_args.value("neutral_seconds",0.f)}};
                }
                if (motion_.start(*this, std::move(job))) send_ok(motion_.summary(*this));
                else send_err(-32000, motion_.last_error);
            } catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (call_name == "remove_animation" || call_name == "restore_animation") {
            if (!call_args.contains("name") || !call_args["name"].is_string()) {
                send_err(-32602,"Specify a clip name.");
                continue;
            }
            motion_.set_removed(*this,call_args["name"].get<std::string>(),call_name=="remove_animation");
            if (motion_.last_error.empty()) send_ok(motion_.summary(*this));
            else send_err(-32000,motion_.last_error);
        } else if (call_name=="setup_gemx" || call_name=="capture_gemx") {
            try {
                motion_.page=StudioPanel::animations;
                Json job={{"action",call_name=="setup_gemx" ? "gemx_setup" : "gemx"},
                          {"backend",call_args.value("backend","auto")}};
                if (call_name=="capture_gemx") {
                    job["source"]=call_args.at("source").get<std::string>();
                    job["name"]=call_args.value("name","capture");
                    job["start"]=call_args.value("start",0.);
                    job["duration"]=call_args.value("duration",0.);
                    job["camera"]=call_args.value("camera","static");
                    job["edit"]=call_args.value("edit",true);
                }
                if (motion_.start(*this,std::move(job))) send_ok(motion_.summary(*this));
                else send_err(-32000,motion_.last_error);
            } catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (call_name == "preview_animation" || call_name == "generate_take" || call_name == "layer_face" || call_name=="export_soma" || call_name=="import_soma" ||
                   call_name == "export_cascadeur" || call_name == "import_blend" ||
                   call_name == "pull_cascadeur" || call_name == "import_cascadeur" || call_name == "save_take") {
            try {
                motion_.page = StudioPanel::animations;
                const auto name = call_args.value("name",std::string{"new_take"});
                if (call_name == "preview_animation") {
                    if (clip_removed(name) || name.starts_with("Preview / "))
                        throw std::runtime_error("Clip not found in the list.");
                    const auto i = std::ranges::find(motion_.takes,name,&StudioMotion::Take::label);
                    if (i != motion_.takes.end()) motion_.select(*this,*i);
                    else if (std::ranges::find(preview_clips_,name,&AnimationClip::name)!=preview_clips_.end())
                        motion_.select(*this,{name,{{"action","embedded"}}});
                    else throw std::runtime_error("Clip not found");
                } else if (call_name=="import_soma") {
                    if(!soma::supported(active_skeleton())) throw std::runtime_error("Choose a SOMA character.");
                    motion_.start(*this,{{"action","npz"},{"name",name},{"source",call_args.at("source").get<std::string>()}});
                } else if (call_name == "export_soma") {
                    motion_.start(*this,{{"action","export_soma"},{"name",motion_.current}});
                } else if (call_name == "layer_face") {
                    motion_.layer_face(*this,name);
                } else if (call_name == "save_take") {
                    const float start = call_args.value("first",0.f);
                    const float end = call_args.value("last",motion_.original.duration_seconds);
                    const float speed = call_args.value("speed",1.f);
                    if (start < 0 || end <= start || end > motion_.original.duration_seconds || speed<.1f || speed>3.f)
                        throw std::runtime_error("Invalid timing");
                    motion_.first = start; motion_.last=end; motion_.speed=speed;
                    motion_.in_place=call_args.value("in_place",motion_.in_place);
                    motion_.loop=call_args.value("loop",motion_.loop);
                    copy_cstr(motion_.title.data(),motion_.title.size(),name);
                    motion_.save_copy(*this);
                } else if (call_name == "generate_take") {
                    motion_.model = call_args.value("model",std::string{"rp"}) == "seed";
                    motion_.detect();
                    auto request = motion_.generation("generate");
                    request["name"] = name;
                    request["prompt"] = call_args.at("prompt").get<std::string>();
                    for (auto key : {"seed","frames","steps"}) if (call_args.contains(key)) request[key]=call_args.at(key).get<int>();
                    motion_.start(*this,std::move(request));
                } else if (call_name == "export_cascadeur") {
                    motion_.start(*this,{{"action","export"},{"name",preview_clip()},{"open",call_args.value("open",false)}});
                } else if (call_name == "pull_cascadeur") {
                    if (motion_.last_export.empty()) throw std::runtime_error("Export a clip first.");
                    motion_.start(*this,{{"action","pull"},{"source",path_utf8(motion_.last_export)},{"name",name}});
                } else {
                    motion_.start(*this,{{"action",call_name == "import_blend" ? "blend" : "return"},
                        {"source",call_args.at("path").get<std::string>()},{"name",name},{"rig",call_args.value("rig",std::string{})}});
                }
                if (motion_.last_error.empty()) send_ok(motion_.summary(*this));
                else send_err(-32000,motion_.last_error);
            } catch (const std::exception& e) { send_err(-32602,e.what()); }
        } else if (call_name == "get_character_summary") {
            Json summary;
            if (imported_) {
                const auto& doc = *imported_;
                Json clips = Json::array(), morphs = Json::object();
                for (const auto& clip : preview_clips_) clips.push_back(clip.name);
                for (const auto& c : doc.controls) {
                    morphs[c.name] = {{"value", c.value}, {"pinned", c.pinned}};
                }
                summary = {
                    {"slug", motion_.has_body ? package_.identity.slug : doc.name}, {"display_name", package_.identity.display_name},
                    {"workspace", motion_.page == StudioPanel::wardrobe ? "outfit" : motion_.has_body ? "gnm_body" : "imported"},
                    {"character_path", path_utf8(character_path_)},
                    {"project_directory", path_utf8(project_directory_)},
                    {"pose_path", path_utf8(motion_.binary_project ? motion_.dev.archive(character_path_) : doc.pose_path)},
                    {"vertex_count", doc.vertex_count}, {"triangle_count", doc.triangle_count},
                    {"bone_count", doc.skeleton.bones.size()}, {"submesh_count", doc.parts.size()},
                    {"default_clips", std::move(clips)}, {"morphs", std::move(morphs)},
                    {"clip", preview_clip_name_}, {"time", preview_time_}, {"paused", preview_paused_},
                    {"dirty", package_dirty_},
                };
                if (motion_.binary_project && !motion_.profile_path.empty()) {
                    summary["game_model"] = path_utf8(character_path_);
                    summary["source_archive"] = path_utf8(motion_.dev.archive(character_path_));
                }
                if (!package_.gnm_head.empty()) {
                    if (!motion_.binary_project) {
                        summary["gnm_head"] = path_utf8(package_.gnm_head);
                        summary["studio_model"] = path_utf8(doc.pose_path.parent_path()/"studio.naneasset.json");
                    }
                    summary["game_model"] = path_utf8(motion_.game_model(*this));
                    summary["rig_bones"] = doc.skeleton.bones.size() - doc.controls.size();
                }
            } else {
                summary = character_summary_json(package_, character_path_, project_directory_,
                    preview_mesh(), active_workspace_, last_cook_verified_);
                const auto& slug = package_.identity.slug;
                const auto game = project_directory_/"assets/characters"/slug/(slug+".naneasset.json");
                std::error_code ec;
                if (std::filesystem::is_regular_file(game,ec) || (motion_.dev.workspace && last_cook_report_))
                    summary["game_model"] = path_utf8(game);
                if (!package_.gnm_head.empty()) {
                    summary["gnm_head"] = path_utf8(package_.portrait_source && package_.portrait_source->head()==package_.gnm_head ?
                        package_.portrait_source->file : package_.gnm_head);
                    summary["clip"] = preview_clip_name_;
                    summary["clips"] = Json::array();
                    for (const auto& clip : preview_clips_) summary["clips"].push_back(clip.name);
                    for (const auto& c : package_.morph_controls)
                        summary["morphs"][c.name] = {{"value", c.value}, {"pinned", c.pinned}};
                }
            }
            const auto& vis = renderer_.visibility_statistics();
            summary["preview_render"] = Json{
                {"pending", preview_rebuild_requested_ || brush_preview_.dirty() || brush_preview_worker_.pending()},
                {"error", preview_error_},
                {"camera_distance", orbit_distance_},
                {"drawn_triangles", vis.triangles},
                {"lod_instances", vis.lod_instances},
                {"global_aa", to_token(renderer_.anti_aliasing().method)},
                {"resident_models", renderer_.resident_editor_model_count()},
                {"character_ready", preview_available_ && submitted_scene_revision_ != 0},
                {"grid_visible", show_grid_},
            };
            send_ok(summary);
        } else if (call_name == "set_morph") {
            if ((!imported_ && package_.morph_controls.empty()) ||
                !call_args.contains("name") || !call_args["name"].is_string() ||
                !call_args.contains("value")) {
                send_err(-32602, "set_morph requires an imported character, name and value.");
                continue;
            }
            auto& controls = imported_ ? imported_->controls : package_.morph_controls;
            const auto it = std::ranges::find(controls, call_args["name"].get<std::string>(),
                                               &ImportedCharacter::Control::name);
            const auto& value = call_args["value"];
            if (it == controls.end() || (!value.is_null() &&
                    (!value.is_number() || std::abs(value.get<double>()) > 1.0))) {
                send_err(-32602, "Unknown morph or weight outside [-1, 1]. Use null to unpin.");
                continue;
            }
            it->pinned = !value.is_null();
            if (it->pinned) it->value = value.get<float>();
            mark_package_dirty();
            send_ok(Json{{"name", it->name}, {"pinned", it->pinned}});
        } else if (call_name == "delete_character" || call_name == "restore_character") {
            try {
                const bool restore = call_name == "restore_character";
                const auto target = call_args.value("path",std::string{});
                CharacterTrashEntry entry;
                if (restore) {
                    const auto it = std::ranges::find_if(motion_.trash,[&](const auto& item) {
                        return path_utf8(project_directory_/item.document) == target;
                    });
                    if (it == motion_.trash.end()) { send_err(-32602,"Select a path from Trash."); continue; }
                    entry = *it;
                } else {
                    if (target.empty() || target != path_utf8(character_path_)) {
                        send_err(-32602,"Confirm with the exact active_character path.");
                        continue;
                    }
                    entry = motion_.active_entry(*this);
                }
                motion_.change_trash(*this,tool,entry,restore);
                send_ok(Json{{"path",target},{"in_trash",!restore},{"active_character",path_utf8(character_path_)}});
            } catch (const std::exception& e) { send_err(-32000,e.what()); }
        } else if (call_name == "list_project_characters") {
            refresh_project_characters();
            Json chars_arr = Json::array();
            for (const DiscoveredCharacterEntry& entry : project_characters_) {
                chars_arr.push_back(Json{
                    {"label", entry.label},
                    {"path", path_utf8(entry.path)},
                });
            }
            Json trash = Json::array();
            for (const auto& item : motion_.trash)
                trash.push_back({{"path",path_utf8(project_directory_/item.document)},{"hidden",item.hidden}});
            send_ok(Json{
                {"project_directory", path_utf8(project_directory_)},
                {"active_character", path_utf8(character_path_)},
                {"characters", chars_arr},
                {"trash", trash},
            });
        } else if (call_name == "load_character") {
            const std::string path_str = call_args.value("path", std::string{});
            const std::string slug_str = call_args.value("slug", std::string{});
            std::filesystem::path target_path;
            if (!path_str.empty()) {
                target_path = std::filesystem::path(std::u8string(path_str.begin(), path_str.end()));
            } else if (!slug_str.empty()) {
                target_path = character_by_slug(project_directory_, slug_str);
            } else {
                send_err(-32602, "load_character requires 'path' or 'slug'.");
                continue;
            }
            std::string err;
            if (load_character_file(target_path, tool, err)) {
                send_ok(Json{
                    {"loaded", true},
                    {"slug", package_.identity.slug},
                    {"path", path_utf8(character_path_)},
                });
            } else {
                send_err(-32000, err);
            }
        } else if (call_name == "edit_gnm_body") {
            if (motion_.build_body(*this,call_args.contains("params") ? call_args.at("params") : call_args))
                send_ok(motion_.summary(*this));
            else send_err(-32000,motion_.last_error);
        } else if (call_name == "new_character") {
            const std::string slug_str = call_args.value("slug", std::string{"new_character"});
            const std::string name_str = call_args.value("name", std::string{"New Character"});
            if (call_args.value("base_model","gnm_body")=="gnm_body") {
                auto options=call_args.value("params",Json::object());
                if (!options.is_object()) { send_err(-32602,"Invalid GNM Body parameters."); continue; }
                for (const auto* key : {"seed","face_seed","height"})
                    if (call_args.contains(key)) options[key]=call_args.at(key);
                auto slug=sanitize_character_slug(slug_str);
                if (motion_.build_body(*this,options,slug.empty() ? "hero" : slug,name_str))
                    send_ok(motion_.summary(*this));
                else send_err(-32000,motion_.last_error);
                continue;
            }
            const std::string gender_str = call_args.value("gender", std::string{"female"});
            const std::string role_str = call_args.value("role", std::string{"npc"});
            const auto base = parse_character_base_model(call_args.value("base_model", "classic"));
            const auto tier = parse_character_detail_tier(call_args.value("detail_tier", "medium"));
            if (!base || !tier) {
                send_err(-32602, "Unknown base_model or detail_tier");
                continue;
            }
            const CharacterGender g = parse_character_gender(gender_str)
                .value_or(CharacterGender::female);
            const CharacterRole r = parse_character_role(role_str)
                .value_or(CharacterRole::npc);
            const std::string clean_slug = sanitize_character_slug(slug_str);
            const std::string final_slug = clean_slug.empty() ? "hero" : clean_slug;
            CharacterPackage new_pkg = make_studio_character_template(
                final_slug, name_str, g, r);
            new_pkg.body.base_model = *base;
            new_pkg.body.detail_tier = *tier;
            const std::filesystem::path target_path =
                default_character_package_path(project_directory_, final_slug);
            std::error_code ec;
            if (std::filesystem::exists(target_path,ec) || ec || trashed_package(project_directory_,target_path.filename())) {
                send_err(-32602,"A character with this slug already exists in the project or Trash.");
                continue;
            }
            apply_new_character(std::move(new_pkg), target_path, tool);
            send_ok(Json{
                {"created", true},
                {"slug", package_.identity.slug},
                {"path", character_path_.generic_string()},
            });
        } else if (imported_ && call_name != "save_character" && call_name != "request_quit" &&
                   !(motion_.has_body && call_name == "set_workspace_tab")) {
            send_err(-32601, "This operation is unavailable on a cooked model. Open a .nanechar.json package.");
        } else if (call_name == "set_workspace_tab") {
            const std::string tab_str = call_args.contains("workspace")
                ? call_args.value("workspace", std::string{})
                : call_args.value("tab", std::string{});
            const auto parsed = parse_character_studio_workspace(tab_str);
            if (!parsed || (imported_ && *parsed != CharacterStudioWorkspace::anatomy_groom &&
                            *parsed != CharacterStudioWorkspace::wardrobe_paint)) {
                send_err(-32602, "Unknown workspace tab: " + tab_str);
                continue;
            }
            set_workspace(*parsed, &tool);
            send_ok(Json{
                {"workspace", std::string(to_token(*parsed))},
            });
        } else if (call_name == "save_character") {
            std::string err;
            const bool revision = imported_ && motion_.saves_game_model(*this);
            if (save_character(err)) {
                Json result = {{"saved", true}, {"path", path_utf8(revision ? motion_.profile_path :
                    imported_ ? imported_->pose_path : character_path_)}};
                if (imported_ && motion_.binary_project) {
                    result["path"] = path_utf8(motion_.dev.archive(character_path_));
                    result["game_model"] = path_utf8(character_path_);
                }
                if (imported_ && (motion_.has_body || motion_.source.contains("original_model")))
                    result["game_model"] = path_utf8(character_path_);
                else if (!imported_ && last_cook_report_)
                    result["game_model"] = path_utf8(project_directory_/"assets"/last_cook_report_->model_asset_relative);
                send_ok(result);
            } else {
                send_err(-32000, err);
            }
        } else if (call_name == "cook_character") {
            CharacterCookOptions opts{};
            opts.texture_resolution = call_args.value(
                "texture_resolution", 0U);
            const bool verify = call_args.value("verify", true);
            std::string err;
            if (cook_to_project_with_options(opts, verify, err)) {
                send_ok(Json{
                    {"cooked", true},
                    {"verified", last_cook_verified_},
                    {"model_asset", last_cook_report_->model_asset_relative.generic_string()},
                    {"cooked_files", last_cook_report_->cooked_file_count},
                });
            } else {
                send_err(-32000, err);
            }
        } else if (call_name == "request_quit") {
            running_ = false;
            send_ok(Json{{"quitting", true}});
        } else {
            std::string custom_result_str;
            std::string custom_err;
            auto change = CharacterDocumentChange::none;
            if (tool.handle_mcp_custom_method(
                    call_name,
                    call_args.dump(),
                    package_,
                    ollama_,
                    custom_result_str,
                    change,
                    custom_err)) {
                if (change != CharacterDocumentChange::none) {
                    mark_package_dirty();
                    actions.rebuild_preview = true;
                    if (change == CharacterDocumentChange::replace_package) {
                        preview_matches_document_ = false;
                        tool.on_package_loaded(package_);
                    }
                }
                Json parsed = Json::object();
                try {
                    if (!custom_result_str.empty()) {
                        parsed = Json::parse(custom_result_str);
                    }
                } catch (...) {
                    parsed = Json{{"text", custom_result_str}};
                }
                send_ok(parsed);
            } else {
                send_err(-32601, custom_err);
            }
        }
    }
}

} // namespace nane
