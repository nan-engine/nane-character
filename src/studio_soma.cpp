#include "character_studio_shell.hpp"
#include "runtime_assets.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace nane {
namespace {
using Json = nlohmann::json;
using V = glm::vec3;
using Q = glm::quat;
void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
V read3(const Json& j) {
    check(j.is_array() && j.size() == 3, "Expected [x,y,z].");
    V v(j.at(0), j.at(1), j.at(2));
    check(std::isfinite(glm::length(v)), "Invalid vector.");
    return v;
}
Json array3(V v) {
    return {v.x, v.y, v.z};
}
void assign_text(auto& dest, const std::string& text) {
    const auto size = std::min(text.size(), dest.size() - 1);
    std::copy_n(text.begin(), size, dest.begin());
    dest[size] = 0;
}
void push(std::deque<StudioSoma::State>& history, StudioSoma::State&& state) {
    history.push_back(std::move(state));
    std::size_t size = 0;
    for (auto& item : history)
        size += item.doc.bytes();
    while (history.size() > 1 && (history.size() > 48 || size > 96ULL * 1024 * 1024)) {
        size -= history.front().doc.bytes();
        history.pop_front();
    }
}
void select_layer(StudioSoma::State& state, int index) {
    check(index >= 0 && index < int(state.doc.layers.size()), "Select a layer.");
    if (state.layer != index) state.goal = -1;
    state.layer = index;
}
int read_frame(const soma::Document& d, int frame) {
    check(frame >= 0 && frame < d.count(), "Frame outside the take.");
    return frame;
}
struct HelpPage {
    const char* name;
    const char* heading;
};
constexpr HelpPage guide_pages[] = {{"workflow", "## MCP workflow"},
                                    {"commands", "### Command reference"},
                                    {"inspection", "### Inspect a saved edit"},
                                    {"editing", "## Interactive editing"},
                                    {"checks", "### What the checks measure"},
                                    {"loops", "### Looping a walk, run or idle"},
                                    {"storage", "### Storage and interchange"},
                                    {"verification", "## Verification"}};
Json help_topics() {
    Json topics = Json::array({"joints", "all"});
    for (const auto& page : guide_pages)
        topics.push_back(page.name);
    return topics;
}
Json animation_help(const Json& args) {
    const auto topic = args.value("topic", std::string("workflow"));
    Json out = {{"topic", topic}, {"topics", help_topics()}};
    if (topic == "joints") {
        for (int b = 0; b < soma::full_joints; ++b)
            out[b < soma::joints ? "body_joints" : "detail_joints"].push_back(soma::joint_name(b));
        return out;
    }
    // The installed guide is the only source of MCP examples. No client paths are accepted.
    const auto bin = executable_directory();
    check(bin.has_value(), "Cannot locate Character Studio.");
    std::ifstream in(*bin / "character_studio/docs/SOMA_ANIMATION.md", std::ios::binary | std::ios::ate);
    const std::streamoff bytes = in.tellg();
    check(bytes > 0 && bytes <= 256LL * 1024, "Missing or invalid character_studio/docs/SOMA_ANIMATION.md.");
    std::string text(static_cast<std::size_t>(bytes), '\0');
    check(bool(in.seekg(0).read(text.data(), bytes)), "Cannot read SOMA animation guide.");
    if (topic != "all") {
        const auto page = std::ranges::find(guide_pages, topic, &HelpPage::name);
        check(page != std::end(guide_pages), "Unknown topic. Call help without a topic for the list.");
        const auto begin = text.find(page->heading);
        const auto end = page + 1 == std::end(guide_pages) ? text.size() : text.find((page + 1)->heading);
        check(begin < end && end <= text.size(), "The installed guide does not match this Studio version.");
        text = text.substr(begin, end - begin);
    }
    out["markdown"] = std::move(text);
    return out;
}
Json metrics(const soma::Report& r) {
    return {{"slide_m_s", r.slide},
            {"penetration_m", r.penetration},
            {"support_error_m", r.unsupported},
            {"gravity_error_m_s2", r.gravity_error},
            {"ik_error_m", r.target_error},
            {"planted_frames", r.planted},
            {"airborne_frames", r.airborne},
            {"slide_frame", r.slide_frame},
            {"penetration_frame", r.penetration_frame},
            {"support_frame", r.unsupported_frame},
            {"gravity_frame", r.gravity_frame},
            {"ik_frame", r.target_frame}};
}
} // namespace

Json StudioSoma::tool_schema() {
    Json props = Json::object();
    const auto fields = [&](const char* type, std::initializer_list<const char*> names) {
        for (const auto* field : names)
            props[field] = {{"type", type}};
    };
    fields("string", {"action", "name", "joint", "payload", "section", "topic"});
    props["topic"]["enum"] = help_topics();
    fields("integer", {"frames", "layer",        "frame",   "first",      "last",          "index",  "to",
                       "page",   "tool",         "channel", "focus_hand", "interpolation", "radius", "side",
                       "foot",   "contact_mode", "mask",    "kind",       "tail",          "offset", "limit"});
    fields("number",
           {"fps",     "weight",  "key_weight", "close",    "spread",    "fade",   "yaw",       "width", "length",
            "slope_x", "slope_z", "height",     "speed",    "clearance", "smooth", "placement", "lock",  "balance",
            "flight",  "pull",    "travel_x",   "travel_z", "mm",        "x",      "z",         "turn",  "value"});
    fields("boolean", {"discard_changes",
                       "in_place",
                       "rig",
                       "follow",
                       "ghost",
                       "com",
                       "graph",
                       "path",
                       "quad",
                       "playing",
                       "source",
                       "additive",
                       "mute",
                       "solo",
                       "remove_weight",
                       "current",
                       "mirror",
                       "all",
                       "hold_rotation",
                       "enabled",
                       "planted",
                       "preserve_turn"});
    const auto vector = [](int n) {
        return Json{{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", n}, {"maxItems", n}};
    };
    for (const auto* field : {"target", "position", "pole", "center"})
        props[field] = vector(3);
    props["rotation"] = vector(4);
    props["degrees"] = {{"oneOf", Json::array({vector(3), Json{{"type", "number"}}})},
                        {"description", "XYZ angles for key and goal, scalar tolerance for reduce."}};
    props["action"]["enum"] = {"help",          "state",
                               "inspect",       "new",
                               "unbake",        "open",
                               "save",          "close",
                               "undo",          "redo",
                               "seek",          "select",
                               "play",          "compare",
                               "view",          "add",
                               "duplicate",     "remove",
                               "order",         "layer",
                               "move_fade",     "key",
                               "move_key",      "delete_key",
                               "pose",          "grip",
                               "extract_ik",    "goal",
                               "delete_goal",   "move_target",
                               "delete_target", "warp",
                               "contact",       "delete_contact",
                               "platform",      "delete_platform",
                               "cleanup",       "reduce",
                               "retime",        "match",
                               "mix",           "loop",
                               "close_loop",    "event",
                               "move_event",    "delete_event"};
    props["section"]["enum"] = {"layer",       "settings", "events", "contacts",   "rotation",
                                "translation", "fade",     "target", "orientation"};
    props["section"]["description"] = "Read-only inspect. Choose layer for the channel inventory. Other sections "
                                      "accept offset and limit for paged keys or markers.";
    props["frame"]["description"] = "Zero-based sample. Ranges first through last are inclusive.";
    props["joint"]["description"] = "Canonical SOMA name. IK supports LeftHand, RightHand, LeftFoot and RightFoot.";
    props["index"]["description"] = "Goal within layer, event, manual contact or platform. Omit to add.";
    props["to"]["description"] = "Destination frame, new end for retime or destination layer for order.";
    props["rotation"]["description"] = "Local XYZW quaternion.";
    props["position"]["description"] = "Local Hips translation or additive offset in metres.";
    props["target"]["description"] = "Model-space XYZ in metres for IK or the final Hips position of a warp.";
    props["yaw"]["description"] = "Relative warp angle in degrees.";
    props["fade"]["description"] = "Blend duration in seconds.";
    props["mask"]["description"] = "-1 full, 0 root, 1 spine, 2 head, 3/4 left/right arm, 5/6 left/right leg.";
    props["contact_mode"]["description"] = "0 detected, 1 recorded, 2 require agreement.";
    props["kind"]["description"] = "0 generic, 1 footstep, 2 sound, 3/4 hitbox begin/end.";
    props["interpolation"]["description"] = "0 linear/SLERP, 1 smooth, 2 hold.";
    props["source"]["description"] = "Compare to imported source or last saved bake.";
    for (const auto* field : {"layer", "frame", "first", "last", "to", "offset"})
        props[field]["minimum"] = 0;
    const auto range = [&](const char* field, int low, int high) {
        props[field]["minimum"] = low;
        props[field]["maximum"] = high;
    };
    for (const auto* field : {"weight", "key_weight", "close", "smooth", "placement", "lock", "balance", "flight",
                              "pull", "side", "foot"})
        range(field, 0, 1);
    range("frames", 2, soma::max_frames);
    range("fps", 1, 480);
    range("limit", 1, 128);
    range("spread", -1, 1);
    range("interpolation", 0, 2);
    range("contact_mode", 0, 2);
    range("kind", 0, 4);
    range("mask", -1, 6);
    range("radius", 0, 120);
    return {{"name", "soma_animation"},
            {"description", "Edit SOMA-30/77. Choose a clip in preview_animation, then unbake or open its saved "
                            "layers, or start with new. Use state for pose, contacts and errors, inspect for keys "
                            "and settings. Save a new take, close, then export_soma. Call help for the English "
                            "workflow, or help with topic commands or joints."},
            {"inputSchema", {{"type", "object"}, {"properties", std::move(props)}, {"required", {"action"}}}}};
}

Json CharacterStudioShell::soma_command(const Json& a) {
    const auto action = a.at("action").get<std::string>();
    if (action == "help") return animation_help(a);
    check(!tailoring_ && !motion_.process, "Finish the current job before editing animation.");
    if (!soma_) {
        if (action == "state") return {{"editing", false}, {"supported", soma::supported(active_skeleton())}};
        auto editor = std::make_unique<StudioSoma>();
        editor->open(*this, a);
        soma_ = std::move(editor);
    } else if (action == "inspect") {
        return soma_->inspect(*this, a);
    } else if (action == "close") {
        check(!soma_->dirty() || a.value("discard_changes", false),
              "Save the animation or specify discard_changes.");
        soma_->close(*this);
        soma_.reset();
        return {{"editing", false}, {"selected", motion_.current}};
    } else if (action != "state")
        soma_->change(*this, a);
    return soma_->summary(*this);
}

void StudioSoma::open(CharacterStudioShell& s, const Json& a) {
    auto& m = s.motion_;
    const auto& rig = s.active_skeleton();
    check(soma::supported(rig), "Select a SOMA-30 or GNM Body character.");
    for (int b = 0; b < soma::full_joints; ++b)
        render_index[b] = b < soma::joints ? b : soma::detail_bone(rig, b);
    const auto action = a.at("action").get<std::string>();
    if (action == "new") {
        const int frames = a.value("frames", 61);
        source.ticks_per_second = a.value("fps", 30.f);
        check(frames >= 2 && frames <= soma::max_frames && source.ticks_per_second >= 1
                  && source.ticks_per_second <= 480,
              "Use 2-18000 samples at 1-480 fps.");
        source.duration_seconds = float(frames - 1) / source.ticks_per_second;
        source.name = "Bind pose";
        source.looping = false;
        label = source.name;
        state.doc = soma::unbake(rig, source);
        assign_text(name, a.value("name", std::string("soma_take")));
    } else {
        check(action == "open" || action == "unbake", "Start with new, unbake or open.");
        check(!m.current.empty() && !m.original.tracks.empty() && m.info.value("action", "") != "face_video",
              "Select a body animation first.");
        label = m.current;
        if (action == "open") {
            state.doc = m.open_layers(s);
            source = m.original;
            for (auto& t : source.tracks)
                t.bone_index = rig.find_bone_index(t.bone_name);
        } else {
            // The Kimodo library defaults to stationary playback. Keep XZ
            // motion for contact analysis and never mutate the library preview.
            source = m.body_preview(rig, a.value("in_place", false));
            state.doc = soma::unbake(rig, source, m.trimmed_soma(source));
            if (m.info.value("action", "") == "gemx" && soma::has_contacts(state.doc)) {
                // The source IK used the actor's legs. Pin recorded contacts
                // again on the target bind, as editable cleanup settings.
                auto& cleanup = state.doc.cleanup;
                cleanup.contact_mode = 1;
                cleanup.lock = cleanup.placement = 1.f;
            }
        }
        assign_text(name, a.value("name", std::string(m.title.data())));
    }
    result = soma::bake(state.doc, rig, source);
    original_four = s.four_views_;
    previous_time = s.preview_time_;
    s.set_four_views(false);
    s.set_preview_paused(true);
    s.set_preview_time(0);
    s.focus_camera_full_body();
    s.motion_.last_error.clear();
    s.motion_.page = StudioPanel::animations;
    range_end = state.doc.count() - 1;
    assign_text(rename, state.doc.layers.front().name);
}

void StudioSoma::close(CharacterStudioShell& s) {
    s.set_preview_time(previous_time);
    s.set_preview_paused(true);
    s.focus_camera_full_body();
    s.set_four_views(original_four);
    auto& m = s.motion_;
    const auto it = std::ranges::find(m.takes, saved_label, &StudioMotion::Take::label);
    if (it != m.takes.end()) {
        m.select(s, *it);
        s.set_preview_paused(true);
        s.set_status(saved_label, EditorTone::success);
    }
}
void StudioSoma::seek(CharacterStudioShell& s, int frame) {
    s.set_preview_time(state.doc.time(frame));
    s.set_preview_paused(true);
}
void StudioSoma::tick(CharacterStudioShell& s, float dt) {
    if (!s.preview_paused_) {
        const auto& clip = playing();
        s.preview_time_ += dt * play_rate;
        if (s.preview_time_ > clip.duration_seconds) {
            s.preview_time_ = wrap_clip_time(s.preview_time_, clip.duration_seconds, clip.looping);
            if (!clip.looping) s.preview_paused_ = true;
        }
    }
}
void StudioSoma::focus_hand(CharacterStudioShell& s, int side) {
    check(side >= -1 && side < 2, "Choose the left or right hand.");
    s.set_four_views(false);
    if (side < 0) {
        s.focus_camera_full_body();
        return;
    }
    hand = hand_focus = side;
    follow = true;
    s.orbit_distance_ = .44f;
    s.orbit_azimuth_ = side == 0 ? .32f : -.32f;
    s.orbit_elevation_ = 0;
    s.orbit_target_ = {};
    camera_offset = {};
    track_camera(s);
}
void StudioSoma::track_camera(CharacterStudioShell& s) {
    if (!s.four_views_ && s.preview_pose_.bone_count >= soma::joints) {
        const auto& pose = s.preview_pose_.model_space;
        const auto root = V(pose[0][3]);
        V offset = follow ? V(root.x, 0, root.z) : V(0);
        if (hand_focus >= 0) {
            const auto wrist = hand_focus == 0 ? 13 : 19;
            const auto tip = render_index[hand_focus == 0 ? 42 : 64];
            offset =
                follow ? glm::mix(V(pose[wrist][3]), V(pose[tip >= 0 ? tip : wrist + 2][3]), .5f) : camera_offset;
        }
        if (offset != camera_offset) {
            s.orbit_target_ += offset - camera_offset;
            camera_offset = offset;
            s.update_orbit_camera();
        }
    }
}
void StudioSoma::change(CharacterStudioShell& s, const Json& a, unsigned group) {
    const auto action = a.at("action").get<std::string>();
    const auto& rig = s.active_skeleton();
    error.clear();
    message.clear();
    const int frame = read_frame(state.doc, a.value("frame", state.doc.frame(s.preview_time())));
    const float time = state.doc.time(frame);
    if (action == "seek") {
        seek(s, frame);
        return;
    }
    if (action == "view") {
        page = std::clamp(a.value("page", page), 0, 4);
        tool = std::clamp(a.value("tool", tool), 0, 1);
        show_rig = a.value("rig", show_rig);
        follow = a.value("follow", follow);
        ghost = a.value("ghost", ghost);
        show_balance = a.value("com", show_balance);
        graph = a.value("graph", graph);
        curve = std::clamp(a.value("channel", curve), 0, 6);
        path = a.value("path", path);
        s.set_four_views(a.value("quad", s.four_views_));
        if (a.contains("focus_hand")) focus_hand(s, a.at("focus_hand"));
        return;
    }
    if (action == "play") {
        s.set_preview_paused(!a.value("playing", true));
        return;
    }
    if (action == "compare") {
        compare = a.value("source", !compare);
        return;
    }
    if (action == "save") {
        if (a.contains("name")) assign_text(name, a.at("name").get<std::string>());
        saved_label = s.motion_.save_layers(s, *this);
        saved = state.revision;
        last_gesture = 0;
        message = saved_label;
        return;
    }
    if (action == "undo" || action == "redo") {
        auto& from = action == "undo" ? undo : redo;
        auto& to = action == "undo" ? redo : undo;
        check(!from.empty(), "No further history.");
        auto next = soma::bake(from.back().doc, rig, source, from.back().extra_timing);
        push(to, std::move(state));
        state = std::move(from.back());
        from.pop_back();
        result = std::move(next);
        last_gesture = 0;
        compare = false;
        seek(s, frame);
        range_end = std::min(range_end, state.doc.count() - 1);
        range_start = std::min(range_start, range_end);
        new_last = -1;
        assign_text(rename, state.doc.layers[state.layer].name);
        return;
    }
    const int bone = a.contains("joint") ? soma::joint_index(a.at("joint").get<std::string>()) : joint;
    check(bone >= 0 && bone < soma::full_joints, "Select a SOMA joint.");
    auto next = state;
    auto& doc = next.doc;
    int destination = frame;
    select_layer(next, a.value("layer", next.layer));
    auto& layer = doc.layers[next.layer];
    const auto at = [&](const char* key, int fallback) {
        return doc.time(read_frame(doc, a.value(key, fallback)));
    };
    if (action == "select") {
        select_layer(state, next.layer);
        joint = bone;
        state.goal = -1;
        for (int i = 0; i < int(layer.goals.size()); ++i)
            if (layer.goals[i].joint == joint) state.goal = i;
        assign_text(rename, layer.name);
        seek(s, frame);
        return;
    }
    if (action == "add" || action == "duplicate") {
        auto added = action == "add" ? soma::Layer{"Correction", true} : layer;
        added.name = a.value("name", added.name);
        added.additive = a.value("additive", added.additive);
        doc.layers.push_back(std::move(added));
        select_layer(next, int(doc.layers.size()) - 1);
    } else if (action == "remove") {
        check(doc.layers.size() > 1, "Keep at least one layer.");
        doc.layers.erase(doc.layers.begin() + next.layer);
        if (!soma::has_contacts(doc)) doc.cleanup.contact_mode = 0;
        next.layer = std::min(next.layer, int(doc.layers.size()) - 1);
        next.goal = -1;
    } else if (action == "order") {
        const int to = a.at("to");
        check(to >= 0 && to < int(doc.layers.size()), "Invalid layer index.");
        const auto first = doc.layers.begin();
        if (to < next.layer) std::rotate(first + to, first + next.layer, first + next.layer + 1);
        if (to > next.layer) std::rotate(first + next.layer, first + next.layer + 1, first + to + 1);
        next.layer = to;
    } else if (action == "layer") {
        layer.name = a.value("name", layer.name);
        layer.weight = a.value("weight", layer.weight);
        layer.interpolation = a.value("interpolation", layer.interpolation);
        layer.mute = a.value("mute", layer.mute);
        layer.solo = a.value("solo", layer.solo);
        if (a.contains("additive") && a.at("additive") != layer.additive) {
            // Convert relative to bind, so changing mode does not add the
            // entire hip height on top of an existing trajectory.
            for (auto& t : layer.tracks) {
                if (t.bone_index >= soma::joints) continue;
                const auto& bind = rig.bones.at(t.bone_index);
                for (auto& k : t.translations)
                    k.value += layer.additive ? bind.local_bind_translation : -bind.local_bind_translation;
                const auto rotation =
                    layer.additive ? bind.local_bind_rotation : glm::conjugate(bind.local_bind_rotation);
                for (auto& k : t.rotations)
                    k.value = glm::normalize(rotation * k.value);
            }
            layer.additive = a.at("additive").get<bool>();
        }
        if (a.contains("key_weight")) soma::set_weight(layer, time, a.at("key_weight"));
        if (a.value("remove_weight", false))
            std::erase_if(layer.envelope, [&](const auto& k) { return doc.frame(k.time) == frame; });
    } else if (action == "move_fade") {
        const auto value = soma::envelope(layer, time);
        check(std::erase_if(layer.envelope, [&](const auto& k) { return doc.frame(k.time) == frame; }) > 0,
              "No fade key at this frame.");
        destination = read_frame(doc, a.at("to"));
        soma::set_weight(layer, doc.time(destination), value);
    } else if (action == "key" || action == "move_key" || action == "delete_key") {
        auto value = soma::joint_value(layer, rig, bone, time);
        if (a.contains("degrees")) value.rotation = Q(glm::radians(read3(a.at("degrees"))));
        if (a.contains("rotation")) {
            const auto& q = a.at("rotation");
            value.rotation = {q.at(3).get<float>(), q.at(0).get<float>(), q.at(1).get<float>(),
                              q.at(2).get<float>()};
        }
        if (a.contains("position")) {
            check(bone == 0, "Translate Hips or use a hand/foot goal.");
            value.translation = read3(a.at("position"));
        }
        const int reach = a.value("radius", radius);
        check(reach >= 0 && reach <= 120, "Use a key falloff of 0 to 120 frames.");
        if (action == "key" && reach) {
            // Sample the untouched curve for each neighbour. Updating in
            // place would feed previously displaced keys back into the falloff.
            const auto& from = state.doc.layers[next.layer];
            const auto original = soma::joint_value(from, rig, bone, time);
            const auto offset = value.translation - original.translation;
            const auto delta = glm::normalize(glm::conjugate(original.rotation) * value.rotation);
            for (int i = std::max(0, frame - reach); i <= std::min(doc.count() - 1, frame + reach); ++i) {
                const auto u = 1.f - glm::smoothstep(0.f, float(reach), float(std::abs(frame - i)));
                auto v = soma::joint_value(from, rig, bone, doc.time(i));
                v.translation += u * offset;
                v.rotation = glm::normalize(v.rotation * glm::slerp(Q(1, 0, 0, 0), delta, u));
                soma::set_joint(layer, rig, bone, doc.time(i), v);
            }
        } else {
            if (action != "key") soma::erase_joint(layer, bone, doc, frame);
            if (action != "delete_key") soma::set_joint(layer, rig, bone, at("to", frame), value);
        }
    } else if (action == "grip") {
        const int side = a.value("side", 0);
        if (!layer.additive
            && !std::ranges::any_of(layer.tracks, [](const auto& t) { return t.bone_index >= soma::joints; })) {
            doc.layers.push_back(soma::Layer{side == 0 ? "Left grip" : "Right grip"});
            select_layer(next, int(doc.layers.size()) - 1);
        }
        soma::grip(doc.layers[next.layer], rig, side, time, a.value("close", 0.f), a.value("spread", 0.f));
        doc.full = true;
    } else if (action == "pose") {
        auto pose = std::make_unique<SkeletonPose>();
        soma::compose(doc, rig, time, *pose);
        soma::Layer pose_layer{a.value("name", std::string("Pose"))};
        const bool reuse = a.value("current", false), mirror = a.value("mirror", false);
        check(!reuse || !layer.additive, "Key poses on an override layer.");
        constexpr int opposite[]{0,  1,  2,  3,  4,  5,  6,  7,  9,  8,  16, 17, 18, 19, 20,
                                 21, 10, 11, 12, 13, 14, 15, 26, 27, 28, 29, 22, 23, 24, 25};
        for (int b = 0; b < soma::joints; ++b) {
            auto v = pose->local[mirror ? opposite[b] : b];
            if (mirror) {
                v.rotation.y = -v.rotation.y;
                v.rotation.z = -v.rotation.z;
                if (b) v.translation = rig.bones[b].local_bind_translation;
            }
            soma::set_joint(reuse ? layer : pose_layer, rig, b, time, v);
        }
        if (soma::has_detail(doc)) {
            const auto detail = soma::detail_pose(doc, time);
            for (int b = soma::joints; b < soma::full_joints; ++b) {
                const int reflected = b == 30 ? b : b < 53 ? b + 22 : b < 75 ? b - 22 : b == 75 ? 76 : 75;
                BoneLocalTransform value;
                value.rotation = detail[(mirror ? reflected : b) - soma::joints];
                if (mirror) {
                    value.rotation.y = -value.rotation.y;
                    value.rotation.z = -value.rotation.z;
                }
                soma::set_joint(reuse ? layer : pose_layer, rig, b, time, value);
            }
        }
        if (!reuse) {
            doc.layers.push_back(std::move(pose_layer));
            select_layer(next, int(doc.layers.size()) - 1);
        }
    } else if (action == "extract_ik") {
        auto paths = soma::extract_ik(doc, rig, result.clip, a.value("first", range_start),
                                      a.value("last", range_end), a.value("all", false) ? -1 : bone);
        paths.name = a.value("name", paths.name);
        doc.layers.push_back(std::move(paths));
        select_layer(next, int(doc.layers.size()) - 1);
        next.goal = 0;
    } else if (action == "goal" || action == "delete_goal" || action == "delete_target"
               || action == "move_target") {
        int index = a.value("index", -1);
        if (action == "goal" && index == -1) {
            check(std::ranges::find(soma::ends, bone) != soma::ends.end(), "IK targets are hands and feet.");
            auto& g = layer.goals.emplace_back();
            g.joint = bone;
            g.begin = g.end = time;
            g.fade = std::min(.12f, doc.duration);
            auto pose = std::make_unique<SkeletonPose>();
            sample_animation_clip(rig, result.clip, time, false, *pose);
            compute_model_space_pose(rig, *pose);
            g.orientation = glm::normalize(glm::quat_cast(pose->model_space[bone]));
            soma::set_position(g, time, V(pose->model_space[bone][3]));
            index = int(layer.goals.size()) - 1;
        }
        check(index >= 0 && index < int(layer.goals.size()), "Select an IK interval.");
        auto& g = layer.goals[index];
        next.goal = index;
        if (action == "delete_goal") {
            layer.goals.erase(layer.goals.begin() + index);
            next.goal = -1;
        } else if (action == "delete_target" || action == "move_target") {
            const auto matches = [&](const auto& k) { return doc.frame(k.time) == frame; };
            const auto p = soma::position(g, time, layer.interpolation);
            const auto q = soma::orientation(g, time, layer.interpolation);
            const bool pos = std::erase_if(g.positions, matches) > 0;
            const bool rot = std::erase_if(g.orientations, matches) > 0;
            check(pos || rot, "No target key at this frame.");
            if (action == "move_target") {
                destination = read_frame(doc, a.at("to"));
                if (pos) soma::set_position(g, doc.time(destination), p);
                if (rot) soma::set_orientation(g, doc.time(destination), q);
                // A moved single-frame pin follows its diamond. Extend a
                // path if the animator pushes a key beyond its active span.
                if (g.begin == g.end && doc.frame(g.begin) == frame)
                    g.begin = g.end = doc.time(destination);
                else {
                    g.begin = std::min(g.begin, doc.time(destination));
                    g.end = std::max(g.end, doc.time(destination));
                }
            }
            check(!g.positions.empty(), "Keep a position key or unpin the entire interval.");
        } else {
            g.begin = at("first", doc.frame(g.begin));
            g.end = at("last", doc.frame(g.end));
            g.weight = a.value("weight", g.weight);
            g.fade = a.value("fade", g.fade);
            g.hold_rotation = a.value("hold_rotation", g.hold_rotation);
            if (a.contains("target") || a.contains("degrees")) {
                if (!a.contains("first")) g.begin = std::min(time, g.begin);
                if (!a.contains("last")) g.end = std::max(time, g.end);
            }
            if (a.contains("target")) soma::set_position(g, time, read3(a.at("target")));
            if (a.contains("pole")) g.pole = read3(a.at("pole"));
            if (a.contains("degrees")) {
                soma::set_orientation(g, time, Q(glm::radians(read3(a.at("degrees")))));
                g.hold_rotation = true;
            }
        }
    } else if (action == "warp") {
        auto& w = doc.warp;
        w.enabled = a.value("enabled", true);
        w.begin = at("first", doc.frame(w.begin));
        w.end = at("last", doc.frame(w.end));
        w.yaw = a.value("yaw", w.yaw);
        if (a.contains("target"))
            w.target = read3(a.at("target"));
        else if (!state.doc.warp.enabled)
            w.target = result.samples[doc.frame(w.end)].root;
    } else if (action == "contact") {
        doc.contact_edits.push_back(
            {a.at("foot"), a.value("first", frame), a.value("last", frame), a.at("planted")});
    } else if (action == "delete_contact") {
        const int index = a.at("index");
        check(index >= 0 && index < int(doc.contact_edits.size()), "Select a contact edit.");
        doc.contact_edits.erase(doc.contact_edits.begin() + index);
    } else if (action == "platform" || action == "delete_platform") {
        auto& c = doc.cleanup;
        auto& items = c.platforms;
        int index = a.value("index", -1);
        if (action == "platform" && index == -1) {
            const int foot = a.value("foot", 0);
            check(foot == 0 || foot == 1, "Select the left or right foot.");
            auto center = result.samples[frame].feet[foot];
            center.y = soma::ground(c, center).height + .12f;
            index = int(items.size());
            items.push_back({center});
        }
        check(index >= 0 && index < int(items.size()), "Select a platform.");
        if (action == "delete_platform")
            items.erase(items.begin() + index);
        else {
            auto& p = items[index];
            if (a.contains("center")) p.center = read3(a.at("center"));
            p.size = {a.value("width", p.size.x), a.value("length", p.size.y)};
            p.slope = {a.value("slope_x", p.slope.x), a.value("slope_z", p.slope.y)};
        }
    } else if (action == "cleanup") {
        auto& c = doc.cleanup;
        c.enabled = a.value("enabled", c.enabled);
        c.contact_mode = a.value("contact_mode", c.contact_mode);
        c.height = a.value("height", c.height);
        c.slope_x = a.value("slope_x", c.slope_x);
        c.slope_z = a.value("slope_z", c.slope_z);
        c.speed = a.value("speed", c.speed);
        c.clearance = a.value("clearance", c.clearance);
        c.smooth = a.value("smooth", c.smooth);
        c.placement = a.value("placement", c.placement);
        c.lock = a.value("lock", c.lock);
        c.balance = a.value("balance", c.balance);
        c.flight = a.value("flight", c.flight);
        c.pull = a.value("pull", c.pull);
        c.travel.x = a.value("travel_x", c.travel.x);
        c.travel.y = a.value("travel_z", c.travel.y);
    } else if (action == "reduce") {
        const auto old = doc.keys();
        for (auto& l : doc.layers)
            if (&l == &layer || a.value("all", false))
                soma::reduce(l, a.value("mm", mm), a.value("degrees", degrees));
        message = std::to_string(old) + " -> " + std::to_string(doc.keys()) + " keys";
    } else if (action == "retime") {
        const auto edit = soma::retime(doc, a.value("first", range_start), a.value("last", range_end), a.at("to"));
        if (std::ranges::any_of(source.tracks, [](const auto& t) { return t.bone_index >= soma::joints; })) {
            check(next.extra_timing.size() < 256, "Save and reopen the take before further retiming.");
            next.extra_timing.push_back(edit);
        }
        destination = doc.frame(edit.map(time));
    } else if (action == "mix") {
        soma::Extension incoming_data;
        auto clip = s.motion_.match_source(s, a.at("name"), incoming_data);
        soma::overlay_take(doc, rig, std::move(clip), a.value("first", range_start), a.value("last", range_end),
                           a.value("mask", -1), a.value("fade", fade), a.value("additive", false), incoming_data);
        select_layer(next, int(doc.layers.size()) - 1);
    } else if (action == "match") {
        soma::Extension incoming_data;
        auto clip = s.motion_.match_source(s, a.at("name"), incoming_data);
        const auto phase = soma::transition(doc, rig, result.clip, std::move(clip), time, a.value("fade", fade),
                                            {a.value("x", velocity.x), a.value("z", velocity.y)},
                                            a.value("turn", turn), a.value("mask", -1), incoming_data);
        select_layer(next, int(doc.layers.size()) - 1);
        message = "Matched at " + std::to_string(phase) + " s";
    } else if (action == "event") {
        const int kind = a.value("kind", 0);
        check(kind >= 0 && kind <= 4, "Invalid event kind.");
        doc.events.push_back(
            {time, AnimationEventKind(kind), a.at("name"), a.value("payload", ""), a.value("value", 1.f)});
        std::ranges::stable_sort(doc.events, {}, &AnimationEventDef::time_seconds);
    } else if (action == "move_event") {
        const int index = a.at("index");
        check(index >= 0 && index < int(doc.events.size()), "Unknown event.");
        destination = read_frame(doc, a.at("to"));
        doc.events[index].time_seconds = doc.time(destination);
        std::ranges::stable_sort(doc.events, {}, &AnimationEventDef::time_seconds);
    } else if (action == "delete_event") {
        const int index = a.at("index");
        check(index >= 0 && index < int(doc.events.size()), "Unknown event.");
        doc.events.erase(doc.events.begin() + index);
    } else if (action == "close_loop") {
        doc.layers.push_back(soma::close_loop(doc, rig, a.value("tail", std::min(loop_frames, doc.count() - 2)),
                                              a.value("preserve_turn", keep_turn)));
        select_layer(next, int(doc.layers.size()) - 1);
        doc.loop = true;
        destination = doc.count() - 1;
        message = "Loop correction on a new layer";
    } else if (action == "loop")
        doc.loop = a.value("enabled", !doc.loop);
    else
        throw std::runtime_error("Unknown SOMA edit.");
    // Build and validate the entire new result before touching the active edit.
    auto baked = soma::bake(doc, rig, source, next.extra_timing);
    if (!group || last_gesture != group) push(undo, std::move(state));
    redo.clear();
    last_gesture = group;
    state = std::move(next);
    state.revision = ++serial;
    joint = bone;
    if (action == "extract_ik") {
        page = 0;
        tool = 1;
        joint = state.doc.layers[state.layer].goals.front().joint;
        range_start = a.value("first", range_start);
        range_end = a.value("last", range_end);
        destination = std::clamp(destination, range_start, range_end);
        message = "IK paths on a new layer";
    }
    if (state.goal >= 0 && (action == "goal" || action == "move_target" || action == "delete_target")) {
        const auto& g = state.doc.layers[state.layer].goals[state.goal];
        joint = g.joint;
        if (action == "move_target") {
            range_start = state.doc.frame(g.begin);
            range_end = state.doc.frame(g.end);
        }
    }
    if (action == "grip") {
        hand = a.value("side", 0);
        curl = a.value("close", 0.f);
        spread = a.value("spread", 0.f);
        joint = a.value("side", 0) == 0 ? 35 : 57;
        tool = 0;
    }
    result = std::move(baked);
    compare = false;
    assign_text(rename, state.doc.layers[state.layer].name);
    if (action == "retime") {
        range_start = a.value("first", range_start);
        range_end = a.at("to");
        new_last = -1;
        message = "Retimed to frame " + std::to_string(range_end);
    } else if (action == "match") {
        range_end = state.doc.count() - 1;
    }
    seek(s, action == "move_key" ? a.value("to", frame) : destination);
}

Json StudioSoma::inspect(const CharacterStudioShell& s, const Json& a) const {
    const auto& d = state.doc;
    const auto section = a.value("section", std::string("layer"));
    const int layerIndex = a.value("layer", state.layer);
    check(layerIndex >= 0 && layerIndex < int(d.layers.size()), "Select a layer.");
    const auto& l = d.layers[layerIndex];
    const int frame = read_frame(d, a.value("frame", d.frame(s.preview_time())));
    const float time = d.time(frame);
    const int offset = a.value("offset", 0);
    const int limit = a.value("limit", 32);
    check(offset >= 0 && limit >= 1 && limit <= 128, "Use a non-negative offset and a limit of 1 to 128.");
    Json out = {{"section", section}, {"frame", frame}, {"layer", layerIndex}};
    const auto quat = [](Q v) { return Json{v.x, v.y, v.z, v.w}; };
    const auto page_items = [&](const auto& rows, const auto& encode) {
        // Never materialize a full recording just to read a few keyframes.
        const auto total = rows.size();
        const auto end = std::min(total, std::size_t(offset) + std::size_t(limit));
        out["total"] = total;
        out["offset"] = offset;
        out["next"] = end < total ? Json(end) : Json(nullptr);
        auto& items = out["items"] = Json::array();
        for (auto i = std::size_t(offset); i < end; ++i) {
            auto entry = encode(rows[i]);
            entry["index"] = i;
            items.push_back(std::move(entry));
        }
    };
    const auto keys = [&](const auto& rows, const auto& encode) {
        page_items(rows, [&](const auto& k) {
            return Json{{"frame", d.frame(k.time)}, {"seconds", k.time}, {"value", encode(k.value)}};
        });
    };
    if (section == "layer") {
        out["name"] = l.name;
        out["additive"] = l.additive;
        out["fade_keys"] = l.envelope.size();
        out["tracks"] = Json::array();
        for (const auto& t : l.tracks)
            out["tracks"].push_back({{"joint", soma::joint_name(t.bone_index)},
                                     {"rotation", t.rotations.size()},
                                     {"translation", t.translations.size()}});
        out["goals"] = Json::array();
        for (const auto& g : l.goals)
            out["goals"].push_back({{"joint", soma::joint_name(g.joint)},
                                    {"first", d.frame(g.begin)},
                                    {"last", d.frame(g.end)},
                                    {"weight", g.weight},
                                    {"fade", g.fade},
                                    {"pole", array3(g.pole)},
                                    {"hold_rotation", g.hold_rotation},
                                    {"target", g.positions.size()},
                                    {"orientation", g.orientations.size()}});
    } else if (section == "settings") {
        const auto& w = d.warp;
        const auto& c = d.cleanup;
        out["warp"] = {{"enabled", w.enabled},
                       {"first", d.frame(w.begin)},
                       {"last", d.frame(w.end)},
                       {"target", array3(w.target)},
                       {"yaw", w.yaw}};
        out["cleanup"] = {{"enabled", c.enabled},
                          {"height", c.height},
                          {"slope_x", c.slope_x},
                          {"slope_z", c.slope_z},
                          {"contact_mode", c.contact_mode},
                          {"speed", c.speed},
                          {"clearance", c.clearance},
                          {"travel_x", c.travel.x},
                          {"travel_z", c.travel.y},
                          {"smooth", c.smooth},
                          {"placement", c.placement},
                          {"lock", c.lock},
                          {"balance", c.balance},
                          {"flight", c.flight},
                          {"pull", c.pull}};
    } else if (section == "events") {
        page_items(d.events, [&](const auto& e) {
            return Json{{"frame", d.frame(e.time_seconds)},
                        {"seconds", e.time_seconds},
                        {"kind", int(e.kind)},
                        {"name", e.name},
                        {"payload", e.payload},
                        {"value", e.float_param}};
        });
    } else if (section == "contacts") {
        page_items(d.contact_edits, [](const auto& edit) {
            return Json{{"foot", edit.foot}, {"first", edit.first}, {"last", edit.last}, {"planted", edit.planted}};
        });
    } else if (section == "fade") {
        out["value"] = soma::envelope(l, time);
        keys(l.envelope, [](float v) { return v; });
    } else if (section == "rotation" || section == "translation") {
        const int bone = a.contains("joint") ? soma::joint_index(a.at("joint").get<std::string>()) : joint;
        check(bone >= 0 && bone < soma::full_joints, "Select a SOMA joint.");
        const auto it = std::ranges::find(l.tracks, bone, &BoneAnimationTrack::bone_index);
        const BoneAnimationTrack empty;
        const auto& track = it == l.tracks.end() ? empty : *it;
        out["joint"] = soma::joint_name(bone);
        const auto value = soma::joint_value(l, s.active_skeleton(), bone, time);
        if (section == "rotation") {
            out["value"] = quat(value.rotation);
            keys(track.rotations, quat);
        } else {
            out["value"] = array3(value.translation);
            keys(track.translations, array3);
        }
    } else if (section == "target" || section == "orientation") {
        const int index = a.value("index", layerIndex == state.layer ? state.goal : -1);
        check(index >= 0 && index < int(l.goals.size()), "Select an IK interval.");
        const auto& g = l.goals[index];
        out["joint"] = soma::joint_name(g.joint);
        out["index"] = index;
        if (section == "target") {
            out["value"] = array3(soma::position(g, time, l.interpolation));
            keys(g.positions, array3);
        } else {
            out["value"] = quat(soma::orientation(g, time, l.interpolation));
            keys(g.orientations, quat);
        }
    } else
        throw std::runtime_error("Unknown inspection section.");
    return out;
}

Json StudioSoma::summary(const CharacterStudioShell& s) const {
    const auto& doc = state.doc;
    Json layers = Json::array(), contacts = Json::array(), points = Json::object();
    Json platforms = Json::array();
    Json goals = Json::array();
    const auto& l = doc.layers[state.layer];
    for (const auto& g : l.goals)
        goals.push_back({{"joint", s.active_skeleton().bones[g.joint].name},
                         {"first", doc.frame(g.begin)},
                         {"last", doc.frame(g.end)},
                         {"positions", g.positions.size()},
                         {"orientations", g.orientations.size()},
                         {"target", array3(soma::position(g, s.preview_time(), l.interpolation))}});
    for (const auto& p : doc.cleanup.platforms)
        platforms.push_back({{"center", array3(p.center)},
                             {"width", p.size.x},
                             {"length", p.size.y},
                             {"slope_x", p.slope.x},
                             {"slope_z", p.slope.y}});
    for (const auto& layer : doc.layers)
        layers.push_back({{"name", layer.name},
                          {"weight", layer.weight},
                          {"mute", layer.mute},
                          {"solo", layer.solo},
                          {"additive", layer.additive},
                          {"interpolation", layer.interpolation},
                          {"goals", layer.goals.size()},
                          {"tracks", layer.tracks.size()}});
    for (const auto& c : result.contacts)
        contacts.push_back({c.foot == 0 ? "LeftFoot" : "RightFoot", c.first, c.last});
    const auto& rig = s.active_skeleton();
    auto p = std::make_unique<SkeletonPose>();
    sample_animation_clip(rig, playing(), s.preview_time(), false, *p);
    compute_model_space_pose(rig, *p);
    for (int b = 0; b < soma::joints; ++b)
        points[rig.bones[b].name] = array3(V(p->model_space[b][3]));
    for (int b = soma::joints; b < soma::full_joints; ++b)
        if (const int id = soma::detail_bone(rig, b); id >= 0)
            points[soma::joint_name(b)] = array3(V(p->model_space[id][3]));
    return {{"editing", true},
            {"dirty", dirty()},
            {"source", label},
            {"saved", saved_label},
            {"layers", layers},
            {"frame", doc.frame(s.preview_time())},
            {"frames", doc.count()},
            {"fps", doc.rate},
            {"loop", doc.loop},
            {"seam",
             {{"joint", soma::joint_name(result.seam.joint)},
              {"angle_deg", result.seam.angle},
              {"height_m", result.seam.height},
              {"velocity_m_s", result.seam.velocity}}},
            {"events", doc.events.size()},
            {"keys", doc.keys()},
            {"layer", state.layer},
            {"joint", soma::joint_name(joint)},
            {"soma_joints", soma::has_detail(doc) ? 77 : 30},
            {"recorded_contacts",
             std::ranges::count_if(result.recorded, [](char v) { return soma::contact_bits(v) >= 0; })},
            {"contact_mode", doc.cleanup.contact_mode},
            {"contacts", contacts},
            {"platforms", platforms},
            {"goal", state.goal},
            {"targets", goals},
            {"before", metrics(result.before)},
            {"after", metrics(result.after)},
            {"positions", points},
            {"comparing", compare},
            {"message", message}};
}
} // namespace nane
