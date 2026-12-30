#include "soma_animation.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace nane;
using namespace nane::soma;
namespace {
using V = glm::vec3;
using Q = glm::quat;
namespace fs = std::filesystem;

void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template <class F> void rejects(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Bad data was accepted");
}
struct Temp {
    fs::path root = fs::temp_directory_path()
                    / ("nane-soma-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { expect(fs::create_directory(root), "Temp directory"); }
    ~Temp() {
        std::error_code ec;
        for (auto file : {"layers.soma.json", "take.naneanim", "soma77.f32"})
            fs::remove(root / file, ec);
        fs::remove(root, ec);
        if (ec) std::cerr << root << ": " << ec.message() << '\n';
    }
};
CookedSkeletonAsset load(const char* path) {
    std::ifstream stream(path);
    const auto json = nlohmann::json::parse(stream);
    CookedSkeletonAsset rig;
    for (int i = 0; i < joints; ++i) {
        const auto& xyz = json.at("offsets").at(i);
        rig.bones.push_back({json.at("names").at(i), json.at("parent").at(i), V(xyz[0], xyz[1], xyz[2])});
    }
    rig.bones[0].local_bind_translation.y = 1.04f;
    rig.bones.push_back({"morph:smile", 6});
    expect(supported(rig), "SOMA rig");
    return rig;
}
AnimationClip make_clip(const CookedSkeletonAsset& rig) {
    AnimationClip c;
    c.name = "source";
    c.duration_seconds = 1;
    c.looping = false;
    c.events.push_back({.2f, AnimationEventKind::sound_cue, "reload", "latch", .7f});
    for (int b = 0; b < joints; ++b) {
        auto& t = c.tracks.emplace_back();
        t.bone_index = b;
        t.bone_name = rig.bones[b].name;
        for (int i = 0; i <= 30; ++i) {
            const float time = float(i) / 30;
            if (b == 0) t.translations.push_back({time, {.08f * time, 1.025f, 0}});
            const float angle = b == 6 ? std::sin(time * 3.14f) * .45f : 0;
            const auto q = glm::angleAxis(angle, V(0, 1, 0));
            t.rotations.push_back({time, i % 2 ? -q : q});
        }
    }
    c.tracks.push_back({"morph:smile", 30, {{0, {.25f, 0, 0}}, {1, {1, 0, 0}}}});
    return c;
}
void check_details(CookedSkeletonAsset rig) {
    rig.bones.push_back({"left_hand_index_1", 13});
    rig.bones.push_back({"left_hand_index_2", 31});
    const auto src = make_clip(rig);
    Extension extra;
    extra.contacts = std::string(31, '0');
    extra.contacts.replace(6, 9, "123123123");
    extra.contacts[27] = 'c';
    for (int i = 0; i < 31; ++i) {
        auto& frame = extra.rotations.emplace_back();
        frame.fill(Q(1, 0, 0, 0));
        frame[4] = glm::angleAxis(-.01f * i, V(0, 0, 1));
        frame[5] = glm::angleAxis(-.02f * i, V(0, 0, 1));
    }
    Temp tmp;
    const auto detail = tmp.root / "soma77.f32";
    write_detail(detail, extra.rotations);
    extra.rotations = read_detail(detail);
    const auto hex = encode_detail_hex(extra.rotations);
    expect(hex.size() == 2 * fs::file_size(detail) && hex.starts_with("0000000000000000000000000000803f"),
           "SOMA-77 little endian XYZW");
    expect(decode_detail_hex(hex) == extra.rotations, "SOMA-77 Dev detail round trip");
    rejects([&] { decode_detail_hex(hex.substr(1)); });
    rejects([&] { decode_detail_hex("x" + hex.substr(1)); });
    rejects([&] { decode_detail_hex(std::string(hex.size(), '0')); });
    expect(extra.rotations.size() == 31 && extra.slice(.25f, .75f, 31).contacts[15] == '0', "SOMA-77 slice");
    const auto first = extra.slice(.25f, .75f, 31).rotations.front();
    expect(std::abs(glm::angle(first[5]) - .15f) < .0001f, "Slerp finger sample");
    auto d = unbake(rig, src, extra);
    d.cleanup.contact_mode = 1;
    expect(d.layers.size() == 10 && has_detail(d), "Split hands");
    const auto file = tmp.root / "layers.soma.json";
    write_document(file, d, rig);
    d = read_document(file, rig);
    const auto saved = bake(d, rig, src);
    expect(saved.contacts.size() == 2 && saved.extension.contacts == extra.contacts, "Heel and toe labels");
    {
        auto mixed = d;
        Extension incoming;
        incoming.contacts = std::string(31, '8');
        overlay_take(mixed, rig, src, 4, 22, -1, .1f, false, incoming);
        write_document(file, mixed, rig);
        mixed = read_document(file, rig);
        auto baked = bake(mixed, rig, src);
        expect(baked.recorded[9] == '8' && baked.recorded[27] == 'c' && !baked.markers.empty(),
               "Blend recorded contacts");
        mixed.layers.back().mute = true;
        expect(bake(mixed, rig, src).recorded == extra.contacts, "Mute restores contacts");
        mixed.layers.back().mute = false;
        mixed.layers.back().weight = .25f;
        expect(bake(mixed, rig, src).recorded == extra.contacts, "Faint layer preserves original stance");
        mixed.layers.back().weight = 1.f;
        retime(mixed, 6, 15, 24);
        expect(bake(mixed, rig, src).recorded[12] == '8', "Retime contact override");
    }
    const auto native = recover_detail(saved.clip, rig);
    expect(native.size() == 31 && std::abs(glm::angle(native[30][5]) - .9f) < .0001f, "Recover native knuckle");
    expect(glm::angle(saved.extension.rotations[30][4]) > .29f, "Keep original metacarpal");
    auto& l = d.layers.emplace_back(Layer{"Grip"});
    grip(l, rig, 0, d.time(6), 0, 0);
    grip(l, rig, 0, d.time(15), 1, 0);
    const auto changed = bake(d, rig, src);
    expect(glm::angle(changed.extension.rotations[15][5]) > 1.f, "Close left hand");
    expect(glm::angle(changed.extension.rotations[15][27]) < epsilon, "Isolate right hand");
    {
        auto cycle = d;
        auto& hips = cycle.layers[0].tracks.front();
        hips.translations.back().value += V(.04f, .1f, 1);
        hips.rotations.back().value = glm::angleAxis(.85f, V(0, 1, 0)) * glm::angleAxis(.19f, V(1, 0, 0));
        const auto old = bake(cycle, rig, src);
        expect(old.seam.angle > 50 && old.seam.velocity > 1 && old.seam.height > .09f, "Measure end discontinuity");
        cycle.layers.push_back(close_loop(cycle, rig, 8, true));
        const auto smooth = bake(cycle, rig, src);
        expect(smooth.seam.angle < .001f && smooth.seam.height < .00001f && smooth.seam.velocity < .0001f,
               "Match full SOMA pose and travel speed");
        expect(glm::distance(old.samples[22].root, smooth.samples[22].root) < epsilon
                   && glm::distance(V(.12f, 1.025f, 1), smooth.samples.back().root) < epsilon,
               "Preserve path before seam and root travel");
        expect(std::abs(glm::angle(smooth.clip.tracks[0].rotations.back().value) - .85f) < .001f, "Loop with turn");
        cycle.layers.pop_back();
        cycle.layers.push_back(close_loop(cycle, rig, 8, false));
        const auto straight = bake(cycle, rig, src);
        expect(std::abs(straight.clip.tracks[0].rotations.back().value.w) > .99999f, "Loop without turn");
        rejects([&] { close_loop(cycle, rig, 2, true); });
    }
    retime(d, 6, 15, 24);
    expect(d.count() == 40 && d.contacts[36] == 'c', "Retime contacts");
    expect(glm::angle(bake(d, rig, src).extension.rotations[24][5]) > 1.f, "Retime grip");
    rejects([&] { grip(d.layers.back(), rig, 2, 0, 0, 0); });
    rejects([&] { extra.slice(1, 0, 10); });
    extra.rotations.pop_back();
    rejects([&] { unbake(rig, src, extra); });
    extra.rotations[0][4] = Q(0, 0, 0, 0);
    rejects([&] { write_detail(detail, extra.rotations); });
    rejects([&] { read_detail(detail); });
    d.contacts[1] = 'x';
    rejects([&] { validate(d); });
}
void check(const CookedSkeletonAsset& rig) {
    const auto src = make_clip(rig);
    auto d = unbake(rig, src);
    expect(d.count() == 31 && d.layers.size() == 7 && d.keys() == 961, "Unbake groups");
    auto before = bake(d, rig, src);
    expect(before.contacts.size() == 2 && before.before.slide > .079f, "Detect contacts and slide");
    {
        auto trace = d;
        trace.layers.push_back(extract_ik(trace, rig, before.clip, 3, 27, -1));
        auto& paths = trace.layers.back();
        expect(paths.goals.size() == 4 && paths.goals[1].positions.size() == 25
                   && paths.goals[1].orientations.size() == 25,
               "Extract four model-space paths");
        auto replay = bake(trace, rig, src);
        for (int i = 0; i < d.count(); ++i) {
            expect(glm::distance(replay.samples[i].root, before.samples[i].root) < epsilon
                       && glm::distance(replay.samples[i].feet[1], before.samples[i].feet[1]) < epsilon,
                   "Unmodified paths preserve motion");
        }
        const auto turn = glm::angleAxis(.6f, V(0, 1, 0));
        set_orientation(paths.goals[1], d.time(15), turn);
        reduce(paths, .1f, .1f);
        expect(paths.goals[1].positions.size() == 2 && paths.goals[1].orientations.size() == 5,
               "Reduce IK paths independently");
        Temp tmp;
        const auto path = tmp.root / "layers.soma.json";
        write_document(path, trace, rig);
        const auto loaded = read_document(path, rig);
        replay = bake(loaded, rig, src);
        const auto pose = std::make_unique<SkeletonPose>();
        sample_animation_clip(rig, replay.clip, .5f, false, *pose);
        compute_model_space_pose(rig, *pose);
        expect(std::abs(glm::dot(glm::quat_cast(pose->model_space[19]), turn)) > .9999f,
               "Animated wrist orientation");
        rejects([&] { extract_ik(d, rig, before.clip, 0, 5, 0); });
    }
    for (auto& l : d.layers)
        reduce(l, .5f, .25f);
    expect(d.keys() < 100 && d.keys() > 62, "Reduction");
    const auto reduced = bake(d, rig, src);
    auto p = std::make_unique<SkeletonPose>();
    auto q = std::make_unique<SkeletonPose>();
    for (int i = 0; i < d.count(); ++i) {
        sample_animation_clip(rig, src, d.time(i), false, *p);
        sample_animation_clip(rig, reduced.clip, d.time(i), false, *q);
        for (int b = 0; b <= joints; ++b) {
            expect(glm::distance(p->local[b].translation, q->local[b].translation) < .00051f,
                   "Translation tolerance");
            expect(std::abs(glm::dot(p->local[b].rotation, q->local[b].rotation))
                       >= std::cos(glm::radians(.251f) * .5f),
                   "Rotation tolerance");
        }
    }
    d.layers.push_back({"Accent", true});
    auto& add = d.layers.back();
    set_joint(add, rig, 0, 0, {{0, .4f, 0}});
    set_weight(add, 0, 0);
    set_weight(add, 1, 1);
    add.weight = .5f;
    compose(d, rig, .5f, *q);
    expect(std::abs(q->local[0].translation.y - 1.125f) < .0001f, "Additive weight");
    add.interpolation = 1;
    expect(std::abs(envelope(add, .25f) - .15625f) < .00001f, "Eased envelope");
    add.interpolation = 2;
    expect(envelope(add, .999f) == 0 && envelope(add, 1.f) == 1, "Hold keys");
    add.interpolation = 0;
    add.solo = true;
    compose(d, rig, 1, *q);
    expect(std::abs(q->local[0].translation.y - 1.24f) < .0001f, "Solo");
    add.solo = false;
    add.mute = true;
    compose(d, rig, 1, *q);
    expect(std::abs(q->local[0].translation.y - 1.025f) < .0001f, "Mute");
    add.mute = false;
    erase_joint(add, 0, d, 0);
    expect(add.tracks.empty(), "Delete key");
    d.cleanup.lock = d.cleanup.placement = 1;
    const auto locked = bake(d, rig, src);
    std::cout << "Stance slide " << locked.before.slide << " -> " << locked.after.slide << " m/s, depth "
              << locked.before.penetration << " -> " << locked.after.penetration << " m\n";
    expect(locked.after.slide < .005f && locked.after.penetration < .004f, "Foot placement");
    d.contact_edits.push_back({0, 9, 14, false});
    auto edited = bake(d, rig, src);
    expect(edited.contacts.size() == 3 && edited.contacts[0].last == 8 && edited.contacts[1].first == 15,
           "Release contact");
    d.contact_edits.push_back({0, 9, 14, true});
    expect(bake(d, rig, src).contacts.size() == 2, "Manual plant");
    d.cleanup.slope_x = .1f;
    d.cleanup.height = .02f;
    const auto tilted = bake(d, rig, src);
    expect(tilted.after.penetration < .006f && tilted.after.slide < .005f, "Ground plane");
    d.cleanup.slope_x = d.cleanup.height = 0;
    d.cleanup.platforms.push_back({{.14f, .12f, .05f}, {.18f, .45f}});
    const auto step = bake(d, rig, src);
    expect(step.before.penetration > .11f && step.after.penetration < .001f, "Step clearance");
    expect(step.samples[15].feet[0].y - step.samples[15].feet[1].y > .11f, "Different foot heights");
    d.cleanup.platforms.push_back({{.14f, .15f, .05f}, {.18f, .45f}, {0, .16f}});
    const auto ramp = bake(d, rig, src);
    expect(ramp.after.penetration < .001f && std::abs(ground(d.cleanup, {.14f, 0, .15f}).height - .166f) < epsilon,
           "Overlapping ramp");
    {
        Temp temp;
        const auto data = temp.root / "layers.soma.json";
        write_document(data, d, rig);
        const auto copy = read_document(data, rig);
        expect(copy.cleanup.platforms.size() == 2 && copy.cleanup.platforms[1].slope.y == .16f, "Store surfaces");
    }
    d.cleanup.platforms.front().size.x = -1;
    rejects([&] { validate(d); });
    d.cleanup = {};
    add.weight = 1;
    add.envelope.clear();
    for (int b : ends) {
        auto& goal = add.goals.emplace_back();
        goal.joint = b;
        goal.begin = .25f;
        goal.end = .75f;
        goal.hold_rotation = true;
        const V target = b == 13   ? V(.52f, 1.1f, .2f)
                         : b == 19 ? V(-.45f, 1.26f, .22f)
                         : b == 24 ? V(.14f, .14f, .1f)
                                   : V(-.08f, .13f, .04f);
        set_position(goal, .5f, target);
    }
    auto solved = bake(d, rig, src);
    sample_animation_clip(rig, solved.clip, .5f, false, *q);
    compute_model_space_pose(rig, *q);
    for (const auto& g : add.goals) {
        expect(glm::distance(V(q->model_space[g.joint][3]), position(g, .5f)) < .002f, "Multi-effector IK");
        expect(std::abs(glm::quat_cast(q->model_space[g.joint]).w) > .999f, "End orientation");
    }
    {
        auto pinned = unbake(rig, solved.clip);
        auto& path = pinned.layers.emplace_back(extract_ik(pinned, rig, solved.clip, 10, 20, 13));
        const auto wrist = V(q->model_space[13][3]);
        const auto elbow = V(q->model_space[12][3]);
        const auto axis = glm::normalize(wrist - V(q->model_space[11][3]));
        const auto bend = elbow - wrist - axis * glm::dot(elbow - wrist, axis);
        path.goals.front().pole = glm::cross(axis, bend);
        const auto swivelled = bake(pinned, rig, solved.clip);
        sample_animation_clip(rig, swivelled.clip, .5f, false, *p);
        compute_model_space_pose(rig, *p);
        expect(glm::distance(wrist, V(p->model_space[13][3])) < .0001f
                   && glm::distance(elbow, V(p->model_space[12][3])) > .01f,
               "Swivel elbow with pinned wrist");
    }
    set_position(add.goals[0], .5f, {4, 1, 0});
    solved = bake(d, rig, src);
    expect(solved.after.target_error > 2, "Unreachable goal report");
    sample_animation_clip(rig, solved.clip, .5f, false, *q);
    expect(glm::distance(q->local[0].translation, V(.04f, 1.025f, 0)) > .01f
               && std::abs(q->local[2].rotation.w) < .999999f,
           "Spine and pelvis participate");
    for (int b = 1; b < joints; ++b)
        expect(q->local[b].translation == rig.bones[b].local_bind_translation, "No stretching");
    d.warp = {true, .5f, 1, 60, {.1f, 1.2f, 2}};
    auto warped = bake(d, rig, src);
    expect(glm::distance(warped.samples.back().root, d.warp.target) < .0001f, "Warp endpoint");
    expect(warped.samples.front().root == before.samples.front().root, "Warp isolation");
    Temp temp;
    const auto file = temp.root / "layers.soma.json";
    write_document(file, d, rig);
    const auto loaded = read_document(file, rig);
    expect(loaded.contact_edits.size() == 2 && loaded.contact_edits.back().planted, "Contact edits persist");
    expect(loaded.keys() == d.keys() && loaded.layers.back().goals.size() == 4, "Layer serialization");
    const auto again = bake(loaded, rig, src);
    expect(again.samples[15].root == warped.samples[15].root && again.clip.events.at(0).payload == "latch",
           "Round trip");
    expect(again.clip.tracks.back().bone_name == "morph:smile" && again.clip.tracks.back().translations.size() == 2,
           "Extra channels");
    AnimationClip cooked;
    std::string error;
    expect(write_cooked_anim_file(temp.root / "take.naneanim", again.clip, error)
               && load_cooked_anim_file(temp.root / "take.naneanim", cooked, error),
           "Runtime animation round trip");
    expect(cooked.events.size() == 1 && cooked.tracks.size() == 31, "Runtime tracks");
    auto bad = rig;
    bad.bones[4].parent_index = 2;
    expect(!supported(bad), "Topology");
    rejects([&] { read_document(file, bad); });
    bad = rig;
    bad.bones[4].local_bind_translation.x += .1f;
    rejects([&] { read_document(file, bad); });
    std::ofstream(file) << "{}";
    rejects([&] { read_document(file, rig); });
    d.layers.back().goals[0].joint = -1;
    rejects([&] { bake(d, rig, src); });
    d = unbake(rig, src);
    d.layers.front().tracks[0].rotations[2].time = -1;
    rejects([&] { validate(d); });
    d = unbake(rig, src);
    const auto phase = transition(d, rig, src, src, .7f, .2f, {.08f, 0}, 0, -1);
    expect(phase >= 0 && d.duration > 1.f && d.layers.back().envelope.size() == 2, "Motion matching");
    const auto matched = bake(d, rig, src);
    expect(glm::distance(matched.samples[21].root, before.samples[21].root) < .001f, "Transition continuity");
    d = unbake(rig, src);
    auto incoming = src;
    incoming.ticks_per_second = 24;
    incoming.duration_seconds = 25.f / 24.f;
    incoming.events.push_back({incoming.duration_seconds, AnimationEventKind::sound_cue, "end"});
    transition(d, rig, src, incoming, 1.f, .2f, {0, 1}, 0, -1);
    expect(d.count() > 31 && std::abs(d.time(30) - 1.f) < epsilon, "Keep outgoing key times at mixed rates");
    for (const auto& k : d.layers.back().tracks.front().rotations)
        expect(k.time == d.time(d.frame(k.time)), "Snap matched keys to the ruler");
    expect(d.events.back().time_seconds == d.duration, "Match event at final frame");
    auto no_scale = rig;
    no_scale.bones[2].local_bind_scale.x = std::numeric_limits<float>::quiet_NaN();
    expect(!supported(no_scale), "Invalid rest scale");
    d = unbake(rig, src);
    reduce(d.layers.front(), .1f, .1f);
    d.contact_edits.push_back({0, 9, 18, true});
    auto& pin = d.layers[3].goals.emplace_back();
    pin.begin = .3f;
    pin.end = .6f;
    set_position(pin, .4f, {.45f, 1, .2f});
    const auto stretch = retime(d, 3, 15, 27);
    expect(d.count() == 43 && d.frame(d.events.front().time_seconds) == 9, "Retime event");
    expect(d.contact_edits.front().first == 15 && d.contact_edits.front().last == 30, "Retime contact");
    expect(d.frame(pin.begin) == 15 && d.frame(pin.end) == 30 && d.frame(pin.positions[0].time) == 21,
           "Retime pin");
    const auto longer = bake(d, rig, src, std::span(&stretch, 1));
    sample_animation_clip(rig, longer.clip, d.time(21), false, *p);
    sample_animation_clip(rig, src, .4f, false, *q);
    expect(glm::distance(p->local[30].translation, q->local[30].translation) < .00001f, "Morph stays in sync");
    expect(glm::distance(joint_value(d.layers[0], rig, 0, d.time(21)).translation, q->local[0].translation)
               < .00001f,
           "Sparse retiming");
    expect(d.frame(retime(d, 3, 27, 15).map(.7f)) == 12 && d.count() == 31, "Reverse retime");
    rejects([&] { retime(d, 4, 3, 8); });
    rejects([&] { retime(d, 0, 1, 17999); });
    d = unbake(rig, src);
    overlay_take(d, rig, src, 6, 24, 2, .1f, true);
    const auto& mix = d.layers.back();
    expect(mix.tracks.size() == 6 && envelope(mix, .1f) == 0 && envelope(mix, .5f) == 1 && envelope(mix, 1) == 0,
           "Overlay fade and mask");
    const auto mixed = bake(d, rig, src);
    sample_animation_clip(rig, mixed.clip, .5f, false, *q);
    expect(glm::distance(q->local[0].translation, V(.04f, 1.025f, 0)) < .0001f
               && std::abs(glm::angle(q->local[6].rotation) - .9f) < .001f,
           "Additive head overlay");

    d = unbake(rig, src);
    auto& keys = d.layers[0].tracks[0].translations;
    for (int i = 0; i < 31; ++i) {
        keys[i].value = {0, 1.04f, 0};
        if (i > 6 && i < 24) keys[i].value.y += .25f;
    }
    d.cleanup.flight = 1;
    auto jump = bake(d, rig, src);
    std::cout << "Flight frames " << jump.after.airborne << ", acceleration error " << jump.before.gravity_error
              << " -> " << jump.after.gravity_error << " m/s^2\n";
    expect(jump.after.airborne == 17 && jump.after.gravity_error < .01f && jump.before.gravity_error > 10,
           "Ballistic correction");
    expect(src.tracks[0].translations.back().value.x == .08f, "Immutable clip");
}
} // namespace
int main(int argc, char** argv) {
    try {
        expect(argc == 2, "Missing SOMA rig");
        const auto rig = load(argv[1]);
        check(rig);
        check_details(rig);
        std::cout << "SOMA animation tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
