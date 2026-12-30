#include "soma_animation.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <stdexcept>

namespace nane::soma {
namespace {
using Json = nlohmann::json;
constexpr std::size_t limit = 128ULL * 1024 * 1024;
void check(bool condition) {
    if (!condition) throw std::runtime_error("Invalid SOMA layer file or the character bind pose changed.");
}
Json pack(glm::vec3 v) {
    return {v.x, v.y, v.z};
}
Json pack(glm::quat v) {
    return {v.x, v.y, v.z, v.w};
}
glm::vec3 xyz(const Json& a) {
    return {a.at(0), a.at(1), a.at(2)};
}
glm::quat xyzw(const Json& a) {
    return {a.at(3), a.at(0), a.at(1), a.at(2)};
}
template <class Keys> Json curve(const Keys& keys) {
    Json values = Json::array();
    for (const auto& k : keys) {
        values.push_back(k.time);
        if constexpr (std::is_same_v<typename Keys::value_type, Weight>)
            values.push_back(k.value);
        else {
            values.push_back(k.value.x);
            values.push_back(k.value.y);
            values.push_back(k.value.z);
            if constexpr (std::is_same_v<typename Keys::value_type, QuatKey>) values.push_back(k.value.w);
        }
    }
    return values;
}
template <class Keys> void decode(const Json& a, Keys& keys) {
    using K = typename Keys::value_type;
    constexpr int stride = std::is_same_v<K, Weight> ? 2 : std::is_same_v<K, Vec3Key> ? 4 : 5;
    check(a.is_array() && a.size() % stride == 0 && a.size() / stride <= 100000);
    keys.reserve(a.size() / stride);
    for (std::size_t i = 0; i < a.size(); i += stride) {
        if constexpr (stride == 2) keys.push_back({a.at(i), a.at(i + 1)});
        if constexpr (stride == 4) keys.push_back({a.at(i), {a.at(i + 1), a.at(i + 2), a.at(i + 3)}});
        if constexpr (stride == 5) keys.push_back({a.at(i), {a.at(i + 4), a.at(i + 1), a.at(i + 2), a.at(i + 3)}});
    }
}
} // namespace

void write_document(const std::filesystem::path& file, const Document& d, const CookedSkeletonAsset& rig) {
    validate(d);
    check(supported(rig));
    const auto& w = d.warp;
    const auto& c = d.cleanup;
    Json root = {
        {"schema", "nane.soma.layers/1"},
        {"seconds", d.duration},
        {"fps", d.rate},
        {"loop", d.loop},
        {"soma77", has_detail(d)},
        {"soma_contacts", d.contacts},
        {"warp",
         {{"enabled", w.enabled}, {"begin", w.begin}, {"end", w.end}, {"target", pack(w.target)}, {"yaw", w.yaw}}},
        {"cleanup",
         {{"enabled", c.enabled},
          {"contact_mode", c.contact_mode},
          {"height", c.height},
          {"slope_x", c.slope_x},
          {"slope_z", c.slope_z},
          {"clearance", c.clearance},
          {"speed", c.speed},
          {"smooth", c.smooth},
          {"placement", c.placement},
          {"lock", c.lock},
          {"balance", c.balance},
          {"flight", c.flight},
          {"pull", c.pull},
          {"travel", {c.travel.x, c.travel.y}}}},
        {"events", Json::array()}};
    for (int b = 0; b < joints; ++b) {
        const auto& bone = rig.bones[b];
        root["bind"].push_back({bone.name, pack(bone.local_bind_translation), pack(bone.local_bind_rotation)});
    }
    for (const auto& e : d.events)
        root["events"].push_back({e.time_seconds, int(e.kind), e.name, e.payload, e.float_param});
    for (const auto& p : c.platforms)
        root["cleanup"]["platforms"].push_back({pack(p.center), p.size.x, p.size.y, p.slope.x, p.slope.y});
    for (const auto& edit : d.contact_edits)
        root["contacts"].push_back({edit.foot, edit.first, edit.last, edit.planted});
    for (const auto& l : d.layers) {
        Json layer = {{"name", l.name},
                      {"additive", l.additive},
                      {"mute", l.mute},
                      {"solo", l.solo},
                      {"weight", l.weight},
                      {"interpolation", l.interpolation},
                      {"soma_contacts", l.contacts},
                      {"envelope", curve(l.envelope)},
                      {"tracks", Json::array()},
                      {"goals", Json::array()}};
        for (const auto& t : l.tracks)
            layer["tracks"].push_back({{"joint", t.bone_name},
                                       {"xyz", curve(t.translations)},
                                       {"xyzw", curve(t.rotations)},
                                       {"scale", curve(t.scales)}});
        for (const auto& g : l.goals)
            layer["goals"].push_back({{"joint", g.joint},
                                      {"begin", g.begin},
                                      {"end", g.end},
                                      {"fade", g.fade},
                                      {"weight", g.weight},
                                      {"pole", pack(g.pole)},
                                      {"hold_rotation", g.hold_rotation},
                                      {"orientation", pack(g.orientation)},
                                      {"xyzw", curve(g.orientations)},
                                      {"xyz", curve(g.positions)}});
        root["layers"].push_back(std::move(layer));
    }
    const auto bytes = root.dump();
    if (bytes.size() > limit) throw std::runtime_error("Reduce keys or split the take before saving (128 MiB).");
    std::ofstream stream(file, std::ios::binary);
    stream.write(bytes.data(), std::streamsize(bytes.size()));
    stream.close();
    if (!stream) throw std::runtime_error("Could not save SOMA layers.");
}
Document read_document(const std::filesystem::path& file, const CookedSkeletonAsset& rig) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    const auto size = stream.tellg();
    check(supported(rig) && size > 0 && size <= std::streamoff(limit));
    stream.seekg(0);
    const auto j = Json::parse(stream, [](int depth, Json::parse_event_t, Json&) {
        check(depth < 12);
        return true;
    });
    return decode_document(j, rig);
}
Document decode_document(const Json& j, const CookedSkeletonAsset& rig) {
    check(supported(rig));
    check(j.at("schema") == "nane.soma.layers/1" && j.at("bind").size() == joints);
    for (int b = 0; b < joints; ++b) {
        const auto& bone = rig.bones[b];
        const auto& ref = j.at("bind").at(b);
        check(bone.name == ref.at(0).get<std::string>()
              && glm::distance(bone.local_bind_translation, xyz(ref.at(1))) < .0001f
              && std::abs(glm::dot(bone.local_bind_rotation, xyzw(ref.at(2)))) > .99999f);
    }
    Document d;
    d.duration = j.at("seconds");
    d.rate = j.at("fps");
    d.loop = j.at("loop");
    d.full = j.value("soma77", false);
    d.contacts = j.value("soma_contacts", "");
    const auto& w = j.at("warp");
    d.warp = {w.at("enabled"), w.at("begin"), w.at("end"), w.at("yaw"), xyz(w.at("target"))};
    const auto& c = j.at("cleanup");
    d.cleanup = {c.at("height"),  c.at("slope_x"), c.at("slope_z"),   c.at("clearance"),
                 c.at("speed"),   c.at("smooth"),  c.at("placement"), c.at("lock"),
                 c.at("balance"), c.at("flight"),  c.at("pull"),      {c.at("travel").at(0), c.at("travel").at(1)},
                 c.at("enabled")};
    d.cleanup.contact_mode = c.value("contact_mode", 0);
    if (c.contains("platforms")) {
        check(c.at("platforms").is_array() && c.at("platforms").size() <= 32);
        for (const auto& p : c.at("platforms"))
            d.cleanup.platforms.push_back({xyz(p.at(0)), {p.at(1), p.at(2)}, {p.at(3), p.at(4)}});
    }
    check(j.at("events").is_array() && j.at("events").size() <= 4096);
    if (j.contains("contacts")) {
        check(j.at("contacts").is_array() && j.at("contacts").size() <= 512);
        for (const auto& entry : j.at("contacts"))
            d.contact_edits.push_back({entry.at(0), entry.at(1), entry.at(2), entry.at(3)});
    }
    for (const auto& e : j.at("events")) {
        const int kind = e.at(1);
        check(kind >= 0 && kind <= 4);
        d.events.push_back({e.at(0), AnimationEventKind(kind), e.at(2), e.at(3), e.at(4)});
    }
    check(j.at("layers").is_array() && j.at("layers").size() <= max_layers);
    for (const auto& l : j.at("layers")) {
        auto& layer = d.layers.emplace_back();
        layer.name = l.at("name").get<std::string>();
        layer.additive = l.at("additive");
        layer.mute = l.at("mute");
        layer.solo = l.at("solo");
        layer.weight = l.at("weight");
        layer.interpolation = l.value("interpolation", 0);
        layer.contacts = l.value("soma_contacts", "");
        decode(l.at("envelope"), layer.envelope);
        check(l.at("tracks").is_array() && l.at("tracks").size() <= full_joints && l.at("goals").is_array()
              && l.at("goals").size() <= 96);
        for (const auto& t : l.at("tracks")) {
            auto& track = layer.tracks.emplace_back();
            track.bone_name = t.at("joint").get<std::string>();
            track.bone_index = joint_index(track.bone_name);
            decode(t.at("xyz"), track.translations);
            decode(t.at("xyzw"), track.rotations);
            decode(t.at("scale"), track.scales);
        }
        for (const auto& g : l.at("goals")) {
            auto& goal = layer.goals.emplace_back();
            goal.joint = g.at("joint");
            goal.begin = g.at("begin");
            goal.end = g.at("end");
            goal.fade = g.at("fade");
            goal.weight = g.at("weight");
            goal.pole = xyz(g.at("pole"));
            goal.hold_rotation = g.at("hold_rotation");
            goal.orientation = xyzw(g.at("orientation"));
            decode(g.at("xyz"), goal.positions);
            if (g.contains("xyzw")) decode(g.at("xyzw"), goal.orientations);
        }
    }
    validate(d);
    return d;
}
} // namespace nane::soma
