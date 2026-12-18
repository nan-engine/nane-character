#include "character_performance.hpp"
#include "audio_engine.hpp"
#include "performance_metrics.hpp"
#include "png_encoder.hpp"
#include "renderer.hpp"
#include "runtime_assets.hpp"
#include "scene_document.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>

namespace nane {
namespace {
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
struct SdlSession {
    SdlSession() {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
            throw std::runtime_error(SDL_GetError());
    }
    ~SdlSession() noexcept { SDL_Quit(); }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
};

glm::vec3 vec(const Json& j) {
    const auto a = j.get<std::array<float, 3>>();
    for (float x : a)
        if (!std::isfinite(x))
            throw std::runtime_error("Invalid scene vector");
    return {a[0], a[1], a[2]};
}
} // namespace

int run_character_performance(int argc, char** argv) {
    if (argc < 3)
        throw std::runtime_error("Expected --performance <file.json>");
    const auto path = std::filesystem::absolute(argv[2]);
    std::ifstream source(path);
    const auto spec = Json::parse(source);
    const auto root = path.parent_path() / "assets";
    const auto model = spec.at("model").get<std::string>();
    std::filesystem::path dump;
    bool validation = false, once = false, mute = false;
    int scale = 1;
    float offset = 0;
    int count = 1;
    for (int i = 3; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--validation")
            validation = true;
        else if (arg == "--mute")
            mute = true;
        else if (arg == "--once")
            once = true;
        else if (arg == "--scale" && i + 1 < argc)
            scale = std::stoi(argv[++i]);
        else if (arg == "--frames-dir" && i + 1 < argc)
            dump = argv[++i];
        else if (arg == "--start" && i + 1 < argc)
            offset = std::stof(argv[++i]);
        else if (arg == "--frames" && i + 1 < argc)
            count = std::stoi(argv[++i]);
        else
            throw std::runtime_error("Invalid performance argument: " + std::string(arg));
    }
    const bool capture = !dump.empty();
    if (!std::isfinite(offset) || offset < 0 || count < 1 || count > 36000 || scale < 1 || scale > 3 ||
        (!capture && (offset != 0 || count != 1 || scale != 1)) || (capture && once))
        throw std::runtime_error("Invalid performance range");
    const auto width = scale * std::clamp(spec.value("width", 1280), 320, 4096);
    const auto height = scale * std::clamp(spec.value("height", 720), 240, 4096);
    if (width > 4096 || height > 4096)
        throw std::runtime_error("Capture exceeds 4096 pixels");
    const auto fps = std::clamp(spec.value("fps", 30), 1, 120);
    const bool sound = !capture && spec.contains("voice");
    SdlSession session;
    if (capture) {
        std::filesystem::create_directories(dump);
        SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "NANE_OFFSCREEN_CAPTURE", "1", true);
    }
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Nane Character Studio | Performance", width, height,
                         Renderer::window_flags() | (capture ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE)),
        SDL_DestroyWindow);
    if (!window)
        throw std::runtime_error(SDL_GetError());
    Renderer renderer(SkyPanorama{executable_directory().value_or(std::filesystem::path{}) /
                                      "character_studio/character_templates/portrait_studio.png",
                                  true});
    LightingSettings lighting{};
    lighting.dynamic = false;
    lighting.voxel_gi = false;
    lighting.cycle = false;
    renderer.initialize(window.get(), validation, PresentPreference::immediate, RunMode::scene, 1, 0,
                        AntiAliasingSettings{.method = spec.value("msaa", true) ? AntiAliasingMethod::msaa4x
                                                                                : AntiAliasingMethod::smaa,
                                             .smaa_quality = SmaaQuality::high},
                        capture, false, true, lighting);
    static_cast<void>(renderer.set_subsurface_mode(SubsurfaceMode::full_resolution));
    static_cast<void>(renderer.set_tone_mapper(ToneMapper::gt7));
    ExposureSettings exposure{};
    exposure.mode = ExposureMode::fixed;
    exposure.compensation_ev = spec.value("exposure", 0.F);
    static_cast<void>(renderer.set_exposure_settings(exposure));
    renderer.set_vertical_fov_degrees(spec.value("fov", 32.F));
    SceneDocument scene;
    scene.diagnostic_hud = false;
    if (spec.contains("backdrop")) {
        const auto backdrop = scene.create_node("Backdrop", SceneNodeKind::cube);
        auto& wall = scene.node(backdrop)->get();
        wall.transform.translation = {0.F, 1.62F, -.98F};
        wall.transform.scale = {3.F, 3.F, .015F};
        wall.material.base_color = glm::vec4(vec(spec.at("backdrop")), 1.F);
        wall.material.roughness = 1.F;
        wall.material.metallic = 0.F;
    }
    const auto actor = scene.create_node("Performer", SceneNodeKind::model);
    scene.node(actor)->get().asset_path = model;
    for (const auto& light : spec.at("lights")) {
        const auto id = scene.create_node("Light", SceneNodeKind::point_light);
        auto& node = scene.node(id)->get();
        node.transform.translation = vec(light.at("at"));
        node.light.color = vec(light.at("color"));
        node.light.intensity_candela = light.at("power").get<float>();
        node.light.range = 10.F;
    }
    scene.mark_content_changed();
    std::vector<SceneGpuInstance> instances;
    std::vector<SceneModelInstance> models;
    std::vector<ScenePunctualLight> lights;
    std::string error;
    if (!renderer.update_editor_scene(scene.build_render_view(instances, models, lights), root, error))
        throw std::runtime_error(error);
    const auto* skeleton = renderer.find_model_skeleton(model);
    const auto* clips = renderer.find_model_animations(model);
    if (!skeleton || !clips || clips->empty())
        throw std::runtime_error("No animation in performance asset");
    const auto selected = spec.value("clip", clips->front().name);
    const auto it = std::ranges::find(*clips, selected, &AnimationClip::name);
    if (it == clips->end() || it->tracks.empty() || it->duration_seconds <= 0.F)
        throw std::runtime_error("Missing performance clip or empty tracks");
    const auto& clip = *it;
    const auto target = vec(spec.at("target"));
    float yaw = glm::radians(spec.value("yaw", 0.F));
    float distance = spec.value("distance", .8F);
    const auto lift = spec.value("lift", .01F);
    const auto push = spec.value("push", 0.F);
    const auto arc = glm::radians(spec.value("arc", 0.F));
    if (!std::isfinite(distance) || !std::isfinite(yaw) || !std::isfinite(lift) || !std::isfinite(push) ||
        !std::isfinite(arc) || distance < .32F || distance > 4.F)
        throw std::runtime_error("Invalid camera");
    if (capture && offset + static_cast<float>(count - 1) / fps >= clip.duration_seconds)
        throw std::runtime_error("Capture exceeds clip duration");
    AudioEngine audio;
    const auto voice = spec.value("voice", std::string{});
    if (sound) {
        if (!audio.initialize(AudioEngineOptions{.asset_root = root}, error))
            throw std::runtime_error(error);
        audio.set_bus_muted(AudioBusId::voice, mute);
        std::cout << "Audio output " << (audio.hardware_output_active() ? "active" : "unavailable")
                  << (mute ? ", muted" : "") << '\n';
    }
    SkeletonPose pose{};
    int index = 0;
    bool pending = false, paused = false, playing = false;
    Clock::time_point start{};
    auto last_tick = Clock::now();
    float seconds = offset;
    int warmup = 8;
    int attempts = 0;
    std::cout << "Performance " << clip.name << ", " << clip.tracks.size() << " tracks, "
              << clip.duration_seconds << "s, AA " << renderer.anti_aliasing_sample_count_actual() << "x, "
              << renderer.present_mode_name() << '\n';
    for (;;) {
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                return 0;
            if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                renderer.request_resize();
            if (capture)
                continue;
            if (event.type == SDL_EVENT_MOUSE_WHEEL)
                distance = std::clamp(distance - .055F * event.wheel.y, .32F, 4.F);
            if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK))
                yaw += event.motion.xrel * .007F;
            if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat)
                continue;
            if (event.key.key == SDLK_ESCAPE)
                return 0;
            if (event.key.key == SDLK_R) {
                playing = false;
                paused = false;
            }
            if (event.key.key == SDLK_SPACE && playing) {
                paused = !paused;
                if (!paused)
                    start = Clock::now() - std::chrono::duration_cast<Clock::duration>(
                                               std::chrono::duration<float>(seconds));
                if (sound)
                    audio.set_gameplay_paused(paused);
            }
        }
        if (!capture && !warmup && !paused) {
            if (playing)
                seconds = std::chrono::duration<float>(Clock::now() - start).count();
            if (!playing || seconds >= clip.duration_seconds) {
                if (playing && once)
                    break;
                seconds = 0;
                if (sound) {
                    audio.stop_all_audio();
                    audio.set_gameplay_paused(false);
                    if (!audio.play_asset(voice, AudioPlayParams{.bus = AudioBusId::voice}, error))
                        throw std::runtime_error("Performance audio: " + error);
                }
                start = Clock::now();
                playing = true;
            }
        }
        if (sound) {
            const auto now = Clock::now();
            audio.update(std::chrono::duration<float>(now - last_tick).count());
            last_tick = now;
        }
        sample_animation_clip(*skeleton, clip, seconds, false, pose);
        compute_skinning_matrices(*skeleton, pose);
        renderer.set_skinned_model_pose(actor, model, pose.active_skin_matrices());
        const float phase = seconds / clip.duration_seconds;
        const float move = glm::smoothstep(0.F, .4F, phase) * (1.F - glm::smoothstep(.72F, 1.F, phase));
        const float angle = yaw + move * arc;
        const float radius = std::clamp(distance - move * push, .32F, 4.F);
        const glm::vec3 eye = target + glm::vec3(std::sin(angle) * radius, lift, std::cos(angle) * radius);
        if (capture && !warmup && !pending) {
            if (!renderer.request_screenshot())
                throw std::runtime_error("Screenshot request failed");
            pending = true;
        }
        FrameTimings timings{};
        if (!renderer.draw_frame(timings, glm::lookAtRH(eye, target, glm::vec3(0, 1, 0)))) {
            if (capture && ++attempts > 120)
                throw std::runtime_error("No frames rendered");
            continue;
        }
        if (warmup) {
            --warmup;
            continue;
        }
        if (!capture)
            continue;
        if (++attempts > 120)
            throw std::runtime_error("Timed out capturing performance");
        auto frame = renderer.take_completed_screenshot();
        if (!frame)
            continue;
        if (!*frame)
            throw std::runtime_error(frame->error);
        const auto png = encode_png_rgba(frame->rgba, frame->width, frame->height);
        if (!png)
            throw std::runtime_error(png.error);
        std::ofstream file(dump / (std::to_string(index) + ".png"), std::ios::binary);
        file.write(reinterpret_cast<const char*>(png.bytes.data()),
                   static_cast<std::streamsize>(png.bytes.size()));
        file.close();
        if (!file)
            throw std::runtime_error("Unable to write frame");
        if (++index >= count)
            break;
        seconds = offset + static_cast<float>(index) / static_cast<float>(fps);
        pending = false;
        attempts = 0;
    }
    return 0;
}
} // namespace nane
