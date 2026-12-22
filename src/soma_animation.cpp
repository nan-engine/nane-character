#include "soma_animation.hpp"
#include "motion_matching.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace nane::soma {
namespace {
constexpr const char* names[]{"Hips",
                              "Spine1",
                              "Spine2",
                              "Chest",
                              "Neck1",
                              "Neck2",
                              "Head",
                              "Jaw",
                              "LeftEye",
                              "RightEye",
                              "LeftShoulder",
                              "LeftArm",
                              "LeftForeArm",
                              "LeftHand",
                              "LeftHandThumbEnd",
                              "LeftHandMiddleEnd",
                              "RightShoulder",
                              "RightArm",
                              "RightForeArm",
                              "RightHand",
                              "RightHandThumbEnd",
                              "RightHandMiddleEnd",
                              "LeftLeg",
                              "LeftShin",
                              "LeftFoot",
                              "LeftToeBase",
                              "RightLeg",
                              "RightShin",
                              "RightFoot",
                              "RightToeBase"};
constexpr int parents[]{-1, 0, 1,  2,  3,  4,  5,  6, 6,  6,  3,  10, 11, 12, 13,
                        13, 3, 16, 17, 18, 19, 19, 0, 22, 23, 24, 0,  26, 27, 28};
static_assert(std::size(names) == joints && std::size(parents) == joints);

template <class T> T interpolate(T a, T b, float t) {
    return glm::mix(a, b, t);
}
glm::quat interpolate(glm::quat a, glm::quat b, float t) {
    return glm::normalize(glm::slerp(a, b, t));
}
template <class Key, class V> V sample(const std::vector<Key>& curve, float time, V fallback, int mode = 0) {
    if (curve.empty()) return fallback;
    const auto b = std::ranges::lower_bound(curve, time, {}, &Key::time);
    if (b == curve.begin()) return b->value;
    if (b == curve.end()) return curve.back().value;
    const auto& a = *(b - 1);
    if (mode == 2) return b->time - time <= epsilon ? b->value : a.value;
    const auto u = (time - a.time) / (b->time - a.time);
    return interpolate(a.value, b->value, mode == 1 ? glm::smoothstep(0.f, 1.f, u) : u);
}
template <class Key> void put(std::vector<Key>& curve, Key key) {
    auto it = std::ranges::lower_bound(curve, key.time - epsilon, {}, &Key::time);
    if (it != curve.end() && it->time <= key.time + epsilon)
        *it = key;
    else
        curve.insert(it, key);
}

float distance_error(glm::vec3 a, glm::vec3 b) {
    return glm::length(a - b);
}
float distance_error(glm::quat a, glm::quat b) {
    const auto q = glm::conjugate(a) * b;
    return 2.f * std::atan2(glm::length(glm::vec3(q.x, q.y, q.z)), std::abs(q.w));
}
// Split at the largest actual interpolation error. A midpoint split caps
// work on adversarial curves which would otherwise peel off one key at a time.
template <class Key> void simplify(std::vector<Key>& curve, float tolerance, int mode) {
    if (curve.size() < 3) return;
    struct Range {
        std::size_t first, last;
        int depth;
    };
    std::vector<Range> stack{{0, curve.size() - 1, 0}};
    std::vector<bool> keep(curve.size());
    keep.front() = keep.back() = true;
    while (!stack.empty()) {
        auto [a, b, depth] = stack.back();
        stack.pop_back();
        const auto& left = curve[a];
        const auto& right = curve[b];
        auto split = a;
        float worst = tolerance;
        for (auto i = a + 1; i < b; ++i) {
            const float u = (curve[i].time - left.time) / (right.time - left.time);
            const auto expected =
                mode == 2 ? left.value
                          : interpolate(left.value, right.value, mode == 1 ? glm::smoothstep(0.f, 1.f, u) : u);
            const float error = distance_error(curve[i].value, expected);
            if (error > worst) {
                worst = error;
                split = i;
            }
        }
        if (split == a) continue;
        if (depth >= 20) split = (a + b) / 2;
        keep[split] = true;
        stack.push_back({a, split, depth + 1});
        stack.push_back({split, b, depth + 1});
    }
    std::size_t n = 0;
    for (std::size_t i = 0; i < curve.size(); ++i)
        if (keep[i]) curve[n++] = curve[i];
    curve.resize(n);
}
void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
bool within(float v, float lo, float hi) {
    return v >= lo && v <= hi;
}
bool bounded(glm::vec3 v) {
    return glm::all(glm::lessThanEqual(glm::abs(v), glm::vec3(10000)));
}
bool unit(glm::quat q) {
    return within(glm::dot(q, q), .999f, 1.001f);
}
void check_length(float length, float rate) {
    require(within(length, .001f, 600.f) && within(rate, 1.f, 480.f) && std::round(length * rate) < max_frames,
            "Use 1-480 fps and at most 18,000 samples. Trim the take first.");
}
BoneAnimationTrack& track_for(Layer& layer, const CookedSkeletonAsset& rig, int joint) {
    auto it = std::ranges::find(layer.tracks, joint, &BoneAnimationTrack::bone_index);
    if (it != layer.tracks.end()) return *it;
    return layer.tracks.emplace_back(
        BoneAnimationTrack{joint < joints ? rig.bones.at(joint).name : joint_name(joint), joint});
}
} // namespace

const char* joint_name(int b) {
    static constexpr const char* details[]{
        "HeadEnd",           "LeftHandThumb1",   "LeftHandThumb2",   "LeftHandThumb3",   "LeftHandIndex1",
        "LeftHandIndex2",    "LeftHandIndex3",   "LeftHandIndex4",   "LeftHandIndexEnd", "LeftHandMiddle1",
        "LeftHandMiddle2",   "LeftHandMiddle3",  "LeftHandMiddle4",  "LeftHandRing1",    "LeftHandRing2",
        "LeftHandRing3",     "LeftHandRing4",    "LeftHandRingEnd",  "LeftHandPinky1",   "LeftHandPinky2",
        "LeftHandPinky3",    "LeftHandPinky4",   "LeftHandPinkyEnd", "RightHandThumb1",  "RightHandThumb2",
        "RightHandThumb3",   "RightHandIndex1",  "RightHandIndex2",  "RightHandIndex3",  "RightHandIndex4",
        "RightHandIndexEnd", "RightHandMiddle1", "RightHandMiddle2", "RightHandMiddle3", "RightHandMiddle4",
        "RightHandRing1",    "RightHandRing2",   "RightHandRing3",   "RightHandRing4",   "RightHandRingEnd",
        "RightHandPinky1",   "RightHandPinky2",  "RightHandPinky3",  "RightHandPinky4",  "RightHandPinkyEnd",
        "LeftToeEnd",        "RightToeEnd"};
    static_assert(std::size(details) == detail_joints);
    if (b >= 0 && b < joints) return names[b];
    if (b >= joints && b < full_joints) return details[b - joints];
    throw std::runtime_error("Unknown SOMA joint.");
}
int joint_index(std::string_view label) noexcept {
    for (int b = 0; b < full_joints; ++b)
        if (label == joint_name(b)) return b;
    return -1;
}
int group(int bone) noexcept {
    if (bone >= joints) return bone == 30 ? 2 : bone < 53 ? 3 : bone < 75 ? 4 : bone == 75 ? 5 : 6;
    return bone == 0 ? 0 : bone < 4 ? 1 : bone < 10 ? 2 : bone < 16 ? 3 : bone < 22 ? 4 : bone < 26 ? 5 : 6;
}
bool supported(const CookedSkeletonAsset& rig) noexcept {
    if (rig.bones.size() < joints || rig.bones.size() > max_skeleton_bones) return false;
    for (int i = 0; i < joints; ++i) {
        const auto& b = rig.bones[i];
        if (b.name != names[i] || b.parent_index != parents[i] || !bounded(b.local_bind_translation)
            || !unit(b.local_bind_rotation) || !within(glm::length(b.local_bind_scale - glm::vec3(1)), 0, .001f))
            return false;
    }
    return true;
}
CookedSkeletonAsset body(const CookedSkeletonAsset& rig) {
    require(supported(rig), "Select a SOMA-30 character (GNM Body or Kimodo rig).");
    CookedSkeletonAsset result;
    result.bones.assign(rig.bones.begin(), rig.bones.begin() + joints);
    return result;
}

int Document::count() const noexcept {
    return std::max(1, int(std::round(duration * rate))) + 1;
}
float Document::time(int f) const noexcept {
    const int last = count() - 1;
    return float(double(duration) * std::clamp(f, 0, last) / last);
}
int Document::frame(float t) const noexcept {
    return int(std::round(std::clamp(t / duration, 0.f, 1.f) * float(count() - 1)));
}
std::size_t Document::keys() const noexcept {
    std::size_t n = 0;
    for (const auto& l : layers) {
        for (const auto& t : l.tracks)
            n += t.translations.size() + t.rotations.size() + t.scales.size();
        for (const auto& g : l.goals)
            n += g.positions.size() + g.orientations.size();
        n += l.envelope.size();
    }
    return n;
}
std::size_t Document::bytes() const noexcept {
    std::size_t n = sizeof(Document) + contacts.capacity() + layers.capacity() * sizeof(Layer)
                    + events.capacity() * sizeof(AnimationEventDef) + contact_edits.capacity() * sizeof(ContactEdit)
                    + cleanup.platforms.capacity() * sizeof(Platform);
    for (const auto& e : events)
        n += e.name.capacity() + e.payload.capacity();
    for (const auto& l : layers) {
        n += l.name.capacity() + l.contacts.capacity() + l.tracks.capacity() * sizeof(BoneAnimationTrack)
             + l.goals.capacity() * sizeof(Goal) + l.envelope.capacity() * sizeof(Weight);
        for (const auto& t : l.tracks)
            n += t.bone_name.capacity() + (t.translations.capacity() + t.scales.capacity()) * sizeof(Vec3Key)
                 + t.rotations.capacity() * sizeof(QuatKey);
        for (const auto& g : l.goals)
            n += g.positions.capacity() * sizeof(Vec3Key) + g.orientations.capacity() * sizeof(QuatKey);
    }
    return n;
}

bool has_contacts(const Document& d) noexcept {
    return !d.contacts.empty() || std::ranges::any_of(d.layers, [](const Layer& l) { return !l.contacts.empty(); });
}
void validate(const Document& d) {
    check_length(d.duration, d.rate);
    require(!d.layers.empty() && d.layers.size() <= max_layers && d.keys() <= 1800000,
            "Layer or key limit exceeded.");
    const auto check = [&](const auto& keys, auto valid) {
        require(keys.size() <= 100000, "Too many keys on one curve.");
        float last = -1.f;
        for (const auto& k : keys) {
            require(k.time > last && within(k.time, 0, d.duration) && valid(k.value), "Invalid key time or value.");
            last = k.time;
        }
    };
    std::size_t goals = 0;
    const auto weight = [](float w) { return within(w, 0, 1); };
    const auto labels = [&](const std::string& values) {
        return values.empty()
               || (values.size() == std::size_t(d.count())
                   && std::ranges::all_of(values, [](char ch) { return contact_bits(ch) >= 0 || ch == '-'; }));
    };
    for (const auto& l : d.layers) {
        require(labels(l.contacts), "Invalid foot contacts on layer.");
        require(!l.name.empty() && l.name.size() <= 128 && weight(l.weight), "Invalid layer name or weight.");
        require(l.interpolation >= 0 && l.interpolation <= 2, "Unknown interpolation mode.");
        check(l.envelope, weight);
        std::array<bool, full_joints> used{};
        for (const auto& t : l.tracks) {
            const int b = t.bone_index;
            require(b >= 0 && b < full_joints && !used[b] && t.bone_name == joint_name(b)
                        && (b < joints || (t.translations.empty() && t.scales.empty())),
                    "Invalid SOMA track.");
            used[b] = true;
            check(t.translations, bounded);
            check(t.rotations, unit);
            check(t.scales, [](glm::vec3 v) { return glm::length(v - glm::vec3(1)) < .001f; });
        }
        goals += l.goals.size();
        for (const auto& g : l.goals) {
            require(std::ranges::find(ends, g.joint) != ends.end() && !g.positions.empty()
                        && within(g.begin, 0, d.duration) && within(g.end, g.begin, d.duration)
                        && within(g.fade, 0, d.duration) && weight(g.weight) && bounded(g.pole)
                        && unit(g.orientation),
                    "Check the IK effector, interval, pole and weight.");
            check(g.positions, bounded);
            check(g.orientations, unit);
        }
    }
    require(goals <= 96, "Up to 96 IK intervals per take.");
    const auto& w = d.warp;
    require(within(w.begin, 0, d.duration) && within(w.end, w.begin, d.duration) && (!w.enabled || w.end > w.begin)
                && bounded(w.target) && within(w.yaw, -720, 720),
            "Invalid warp interval or target.");
    const auto& c = d.cleanup;
    require(labels(d.contacts) && c.contact_mode >= 0 && c.contact_mode <= 2
                && (c.contact_mode == 0 || has_contacts(d)),
            "Check the recorded heel and toe contact data.");
    require(within(c.height, -100, 100) && within(c.slope_x, -2, 2) && within(c.slope_z, -2, 2)
                && within(c.clearance, 0, 1) && within(c.speed, 0, 50) && weight(c.smooth) && weight(c.placement)
                && weight(c.lock) && weight(c.balance) && weight(c.flight) && weight(c.pull)
                && within(c.travel.x, -50, 50) && within(c.travel.y, -50, 50),
            "Check cleanup settings.");
    require(c.platforms.size() <= 32, "Up to 32 raised platforms per take.");
    for (const auto& p : c.platforms)
        require(bounded(p.center) && within(p.center.y, -100, 100) && within(p.size.x, .02f, 100)
                    && within(p.size.y, .02f, 100) && within(p.slope.x, -2, 2) && within(p.slope.y, -2, 2),
                "Check the ground platform dimensions, elevation and slopes.");
    require(d.events.size() <= 4096, "Too many events.");
    require(d.contact_edits.size() <= 512, "Too many manual contacts.");
    for (auto edit : d.contact_edits)
        require((edit.foot == 0 || edit.foot == 1) && edit.first >= 0 && edit.last >= edit.first
                    && edit.last < d.count(),
                "Invalid manual contact.");
    float previous = 0;
    for (const auto& e : d.events) {
        require(within(e.time_seconds, previous, d.duration) && int(e.kind) <= 4 && e.name.size() <= 1024
                    && e.payload.size() <= 65536 && std::isfinite(e.float_param),
                "Invalid event.");
        previous = e.time_seconds;
    }
}

Document unbake(const CookedSkeletonAsset& rig, const AnimationClip& clip, const Extension& extra) {
    require(supported(rig), "Unbake requires the SOMA-30 hierarchy.");
    check_length(clip.duration_seconds, clip.ticks_per_second);
    Document d;
    d.duration = clip.duration_seconds;
    d.rate = clip.ticks_per_second;
    d.loop = clip.looping;
    d.events = clip.events;
    d.contacts = extra.contacts;
    d.warp.end = d.duration;
    for (auto label : groups)
        d.layers.push_back(Layer{label});
    for (auto t : clip.tracks) {
        const int b = rig.find_bone_index(t.bone_name);
        require(b >= 0, "The source contains a joint missing from this character.");
        if (b >= joints) continue;
        t.bone_index = b;
        for (auto& k : t.rotations) {
            require(glm::length(k.value) > epsilon, "Zero length quaternion in clip.");
            k.value = glm::normalize(k.value);
        }
        d.layers[group(b)].tracks.push_back(std::move(t));
    }
    if (!extra.rotations.empty()) split_detail(d, extra.rotations);
    validate(d);
    return d;
}

void reduce(Layer& layer, float position_mm, float rotation_degrees) {
    require(within(position_mm, 0, 1000) && within(rotation_degrees, 0, 180), "Invalid reduction tolerance.");
    for (auto& t : layer.tracks) {
        simplify(t.translations, position_mm * .001f, layer.interpolation);
        simplify(t.rotations, glm::radians(rotation_degrees), layer.interpolation);
    }
    for (auto& g : layer.goals) {
        simplify(g.positions, position_mm * .001f, layer.interpolation);
        simplify(g.orientations, glm::radians(rotation_degrees), layer.interpolation);
    }
}
void set_joint(Layer& layer, const CookedSkeletonAsset& rig, int joint, float time,
               const BoneLocalTransform& value) {
    auto& t = track_for(layer, rig, joint);
    put(t.rotations, QuatKey{time, glm::normalize(value.rotation)});
    if (joint == 0 || !t.translations.empty()) put(t.translations, Vec3Key{time, value.translation});
}
BoneLocalTransform joint_value(const Layer& l, const CookedSkeletonAsset& rig, int joint, float time) {
    BoneLocalTransform value;
    if (!l.additive && joint < joints) {
        const auto& b = rig.bones.at(joint);
        value = {b.local_bind_translation, b.local_bind_rotation, b.local_bind_scale};
    }
    auto it = std::ranges::find(l.tracks, joint, &BoneAnimationTrack::bone_index);
    if (it == l.tracks.end()) return value;
    value.translation = sample(it->translations, time, value.translation, l.interpolation);
    value.rotation = sample(it->rotations, time, value.rotation, l.interpolation);
    value.scale = sample(it->scales, time, value.scale, l.interpolation);
    return value;
}
void erase_joint(Layer& l, int joint, const Document& d, int frame) {
    // A retimed or trimmed source can contain subframe samples. A ruler
    // diamond represents every channel key displayed at that frame.
    const auto matches = [&](const auto& k) { return d.frame(k.time) == frame; };
    for (auto& t : l.tracks)
        if (t.bone_index == joint) {
            std::erase_if(t.translations, matches);
            std::erase_if(t.rotations, matches);
            std::erase_if(t.scales, matches);
        }
    std::erase_if(l.tracks,
                  [](const auto& t) { return t.translations.empty() && t.rotations.empty() && t.scales.empty(); });
}
void set_position(Goal& g, float time, glm::vec3 v) {
    put(g.positions, Vec3Key{time, v});
}
glm::vec3 position(const Goal& g, float time, int mode) {
    return sample(g.positions, time, glm::vec3(0), mode);
}
void set_orientation(Goal& g, float time, glm::quat q) {
    put(g.orientations, QuatKey{time, glm::normalize(q)});
}
glm::quat orientation(const Goal& g, float time, int mode) {
    return sample(g.orientations, time, g.orientation, mode);
}
Layer extract_ik(const Document& d, const CookedSkeletonAsset& rig, const AnimationClip& clip, int first, int last,
                 int joint) {
    require(supported(rig) && first >= 0 && last >= first && last < d.count()
                && (joint == -1 || std::ranges::find(ends, joint) != ends.end()),
            "Choose a hand, foot or all four effectors.");
    Layer layer{joint == -1 ? "IK / Hands and feet" : "IK / " + rig.bones[joint].name};
    for (const int b : ends) {
        if (joint != -1 && joint != b) continue;
        auto& g = layer.goals.emplace_back();
        g.joint = b;
        g.begin = d.time(first);
        g.end = d.time(last);
        g.fade = 0;
        g.hold_rotation = true;
        const auto samples = std::size_t(last) - std::size_t(first) + 1;
        g.positions.reserve(samples);
        g.orientations.reserve(samples);
    }
    const auto pose = std::make_unique<SkeletonPose>();
    for (int i = first; i <= last; ++i) {
        const float t = d.time(i);
        sample_animation_clip(rig, clip, t, false, *pose);
        compute_model_space_pose(rig, *pose);
        for (auto& goal : layer.goals) {
            const auto& transform = pose->model_space[goal.joint];
            goal.positions.push_back({t, glm::vec3(transform[3])});
            goal.orientations.push_back({t, glm::normalize(glm::quat_cast(transform))});
        }
    }
    return layer;
}
void set_weight(Layer& l, float time, float value) {
    put(l.envelope, Weight{time, value});
}
float envelope(const Layer& l, float time) {
    return sample(l.envelope, time, 1.f, l.interpolation);
}

DetailFrame detail_pose(const Document& d, float time) {
    DetailFrame rotations;
    rotations.fill(glm::quat(1, 0, 0, 0));
    const bool solo = std::ranges::any_of(d.layers, &Layer::solo);
    for (const auto& l : d.layers) {
        if (l.mute || (solo && !l.solo)) continue;
        const auto w = l.weight * envelope(l, time);
        if (w <= 0) continue;
        for (const auto& t : l.tracks)
            if (t.bone_index >= joints && !t.rotations.empty()) {
                auto& v = rotations.at(t.bone_index - joints);
                auto q = sample(t.rotations, time, glm::quat(1, 0, 0, 0), l.interpolation);
                v = interpolate(v, l.additive ? v * q : q, w);
            }
    }
    return rotations;
}

void compose(const Document& d, const CookedSkeletonAsset& rig, float time, SkeletonPose& pose) {
    set_bind_pose(rig, pose);
    const bool solo = std::ranges::any_of(d.layers, &Layer::solo);
    for (const auto& l : d.layers) {
        if (l.mute || (solo && !l.solo)) continue;
        const float w = l.weight * envelope(l, time);
        if (w <= 0) continue;
        for (const auto& t : l.tracks) {
            if (t.bone_index >= joints) continue;
            auto& v = pose.local.at(t.bone_index);
            if (!t.translations.empty()) {
                const auto p = sample(t.translations, time, glm::vec3(0), l.interpolation);
                v.translation = l.additive ? v.translation + p * w : glm::mix(v.translation, p, w);
            }
            if (!t.rotations.empty()) {
                auto q = sample(t.rotations, time, glm::quat(1, 0, 0, 0), l.interpolation);
                if (l.additive) q = v.rotation * q;
                v.rotation = interpolate(v.rotation, q, w);
            }
            if (!t.scales.empty())
                v.scale = glm::mix(v.scale, sample(t.scales, time, glm::vec3(1), l.interpolation), w);
        }
    }
}

float TimeEdit::map(float t) const noexcept {
    if (t <= first) return t;
    if (t >= previous_length) return length;
    if (t >= last) return std::min(length, replacement + (t - last));
    return std::lerp(first, replacement, (t - first) / (last - first));
}
namespace {
template <class K> void retime_keys(std::vector<K>& keys, const TimeEdit& edit, int mode) {
    if (keys.empty()) return;
    // Insert boundary samples before changing either side. Otherwise a
    // sparse track crossing the interval would change outside the selection.
    const auto a = sample(keys, edit.first, keys.front().value, mode);
    const auto b = sample(keys, edit.last, keys.back().value, mode);
    if (keys.front().time < edit.first && keys.back().time > edit.first) put(keys, K{edit.first, a});
    if (keys.front().time < edit.last && keys.back().time > edit.last) put(keys, K{edit.last, b});
    for (auto& k : keys)
        k.time = edit.map(k.time);
    // Extreme compression at long timestamps can map two floats onto
    // one time. Keep the later value at that instant.
    auto n = std::size_t{};
    for (const auto& k : keys) {
        if (n && keys[n - 1].time == k.time) --n;
        keys[n++] = k;
    }
    keys.resize(n);
}
} // namespace
void TimeEdit::apply(BoneAnimationTrack& track, int mode) const {
    retime_keys(track.translations, *this, mode);
    retime_keys(track.rotations, *this, mode);
    retime_keys(track.scales, *this, mode);
}
TimeEdit retime(Document& d, int first, int last, int new_last) {
    require(first >= 0 && first < last && last < d.count() && new_last > first && new_last < max_frames
                && last != new_last,
            "Choose two different frames and a new end frame.");
    const int total = d.count() - 1 + new_last - last;
    const double dt = double(d.duration) / (d.count() - 1);
    const float length = float(dt * total);
    const float rate = std::clamp(float(1.0 / dt), 1.f, 480.f);
    check_length(length, rate);
    require(int(std::round(length * rate)) == total, "Check the source frame rate before retiming.");
    const TimeEdit edit{d.time(first), d.time(last), float(dt * new_last), d.duration, length};
    const auto moved = [&](int f) {
        if (f <= first) return f;
        if (f >= last) return f + new_last - last;
        return first + int(std::round(double(f - first) * (new_last - first) / (last - first)));
    };
    for (auto& l : d.layers) {
        retime_keys(l.envelope, edit, l.interpolation);
        for (auto& t : l.tracks)
            edit.apply(t, l.interpolation);
        for (auto& g : l.goals) {
            g.begin = edit.map(g.begin);
            g.end = edit.map(g.end);
            g.fade = std::min(g.fade, length);
            retime_keys(g.positions, edit, l.interpolation);
            retime_keys(g.orientations, edit, l.interpolation);
        }
    }
    d.warp.begin = edit.map(d.warp.begin);
    d.warp.end = edit.map(d.warp.end);
    const auto remap_labels = [&](std::string& labels) {
        if (labels.empty()) return;
        const auto previous = labels;
        labels.resize(std::size_t(total) + 1);
        for (int i = 0; i <= total; ++i) {
            const int old = i <= first ? i
                            : i >= new_last
                                ? i + last - new_last
                                : first + int(std::round(double(i - first) * (last - first) / (new_last - first)));
            labels[i] = previous.at(old);
        }
    };
    remap_labels(d.contacts);
    for (auto& l : d.layers)
        remap_labels(l.contacts);
    for (auto& e : d.events)
        e.time_seconds = edit.map(e.time_seconds);
    for (auto& c : d.contact_edits) {
        c.first = moved(c.first);
        c.last = moved(c.last);
    }
    d.duration = length;
    d.rate = rate;
    validate(d);
    return edit;
}

namespace {
glm::quat yaw_delta(glm::quat start, glm::quat end) {
    const auto yaw = [](glm::quat q) {
        const auto forward = q * glm::vec3(0, 0, 1);
        if (forward.x * forward.x + forward.z * forward.z > .00001f) return std::atan2(forward.x, forward.z);
        const auto right = q * glm::vec3(1, 0, 0);
        return std::atan2(-right.z, right.x);
    };
    return glm::angleAxis(yaw(end) - yaw(start), glm::vec3(0, 1, 0));
}
} // namespace

LoopSeam measure_seam(const Result& result) {
    LoopSeam seam;
    const auto& tracks = result.clip.tracks;
    const auto& samples = result.samples;
    if (tracks.size() < joints || samples.size() < 2 || !(result.clip.duration_seconds > 0)) return seam;
    const int last = int(samples.size()) - 1;
    glm::quat turn(1, 0, 0, 0);
    auto measure = [&](int b, glm::quat first, glm::quat end) {
        if (!b) {
            turn = yaw_delta(first, end);
            first = turn * first;
        }
        const float error = glm::degrees(distance_error(first, end));
        if (error > seam.angle) {
            seam.angle = error;
            seam.joint = b;
        }
    };
    for (int b = 0; b < joints; ++b) {
        const auto& rotations = tracks[b].rotations;
        if (!rotations.empty()) measure(b, rotations.front().value, rotations.back().value);
    }
    const auto& detail = result.extension.rotations;
    if (!detail.empty())
        for (int i = 0; i < detail_joints; ++i)
            measure(i + joints, detail.front()[i], detail.back()[i]);
    seam.height = std::abs(samples[last].root.y - samples[0].root.y);
    const auto velocity =
        turn * (samples[1].root - samples[0].root) - (samples[last].root - samples[last - 1].root);
    seam.velocity = glm::length(velocity) * float(last) / result.clip.duration_seconds;
    return seam;
}

Layer close_loop(const Document& d, const CookedSkeletonAsset& rig, int tail, bool preserve_turn) {
    const int end = d.count() - 1;
    require(tail >= 3 && tail < end && tail <= 480,
            "Choose 3-480 blend frames and leave the first two poses intact.");
    require(!std::ranges::any_of(d.layers, &Layer::solo), "Turn off solo before matching the loop.");
    const auto pose = std::make_unique<SkeletonPose>();
    const int count = has_detail(d) ? full_joints : joints;
    struct Boundary {
        glm::vec3 root;
        std::array<glm::quat, full_joints> rotation{};
    };
    const auto read = [&](int i) {
        const auto t = d.time(i);
        compose(d, rig, t, *pose);
        Boundary b;
        b.root = pose->local[0].translation;
        for (int j = 0; j < joints; ++j)
            b.rotation[j] = pose->local[j].rotation;
        if (count > joints) std::ranges::copy(detail_pose(d, t), b.rotation.begin() + joints);
        return b;
    };
    const auto a = read(0), b = read(1), y = read(end - 1), z = read(end);
    const glm::quat identity(1, 0, 0, 0);
    const auto turn = preserve_turn ? yaw_delta(a.rotation[0], z.rotation[0]) : identity;
    const auto rise = glm::vec3(0, a.root.y - z.root.y, 0);
    const auto change = (z.root - y.root) - turn * (b.root - a.root);
    Layer layer{"Loop seam", true};
    // The first two offsets are zero. At the last two frames match both the
    // pose and one frame of velocity. Keep planar root displacement intact.
    for (int j = 0; j < count; ++j) {
        const auto target = j == 0 ? turn * a.rotation[j] : a.rotation[j];
        const auto delta = glm::conjugate(a.rotation[j]) * b.rotation[j];
        const auto finish = glm::normalize(glm::conjugate(z.rotation[j]) * target);
        const auto previous = glm::normalize(glm::conjugate(y.rotation[j]) * target * glm::conjugate(delta));
        const auto slope = glm::normalize(glm::conjugate(finish) * previous);
        if (j != 0 && distance_error(finish, identity) < epsilon && distance_error(slope, identity) < epsilon)
            continue;
        for (int k = 0; k <= tail; ++k) {
            const float u = std::clamp(float(k - 1) / float(tail - 2), 0.f, 1.f);
            const float blend = glm::smoothstep(0.f, 1.f, u);
            const float tangent = std::min(2.f, float(tail - k) * u * u);
            BoneLocalTransform offset;
            offset.rotation =
                glm::normalize(glm::slerp(identity, finish, blend) * glm::slerp(identity, slope, tangent));
            offset.translation = rise * blend + change * tangent;
            set_joint(layer, rig, j, d.time(end - tail + k), offset);
        }
    }
    return layer;
}

namespace {
void overlay_detail(const Document& d, Layer& layer, const Extension& extra, int first, int mask) {
    if (mask < 0 && !layer.additive && (has_contacts(d) || !extra.contacts.empty())) {
        layer.contacts.assign(d.count(), '-');
        std::copy(extra.contacts.begin(), extra.contacts.end(), layer.contacts.begin() + first);
    }
    if (extra.rotations.empty()) return;
    for (int b = joints; b < full_joints; ++b) {
        if (mask >= 0 && group(b) != mask) continue;
        auto& track = layer.tracks.emplace_back(BoneAnimationTrack{joint_name(b), b});
        track.rotations.reserve(extra.rotations.size());
        const auto base = glm::conjugate(extra.rotations.front()[b - joints]);
        for (int i = 0; i < int(extra.rotations.size()); ++i) {
            const auto q = extra.rotations[i][b - joints];
            track.rotations.push_back({d.time(first + i), layer.additive ? glm::normalize(base * q) : q});
        }
    }
}
} // namespace
void overlay_take(Document& d, const CookedSkeletonAsset& skeleton, AnimationClip incoming, int first, int last,
                  int mask, float fade, bool additive, const Extension& extra) {
    require(d.layers.size() < max_layers && first >= 0 && first < last && last < d.count() && mask >= -1
                && mask < int(std::size(groups)) && within(fade, 0, 600),
            "Select an interval and a body region.");
    const auto rig = body(skeleton);
    const auto layers = unbake(skeleton, incoming);
    require(layers.keys() > 0, "The take has no SOMA body tracks.");
    bind_clip_to_skeleton(incoming, rig);
    const auto start = d.time(first), end = d.time(last);
    const auto ramp = std::min(fade, (end - start) * .5f);
    Layer layer{"Mix / " + incoming.name, additive};
    if (first > 0) {
        set_weight(layer, d.time(first - 1), 0);
        set_weight(layer, start + ramp, 1);
    }
    if (last < d.count() - 1) {
        set_weight(layer, end - ramp, 1);
        set_weight(layer, d.time(last + 1), 0);
    }
    const auto pose = std::make_unique<SkeletonPose>();
    const auto reference = std::make_unique<SkeletonPose>();
    const auto base = std::make_unique<SkeletonPose>();
    sample_animation_clip(rig, incoming, 0, false, *reference);
    compose(d, rig, start, *base);
    for (int i = first; i <= last; ++i) {
        const float t = incoming.duration_seconds * float(i - first) / float(last - first);
        sample_animation_clip(rig, incoming, t, false, *pose);
        for (int b = 0; b < joints; ++b)
            if (mask < 0 || group(b) == mask) {
                auto v = pose->local[b];
                if (additive) {
                    v.rotation = glm::normalize(glm::conjugate(reference->local[b].rotation) * v.rotation);
                    v.translation -= reference->local[b].translation;
                } else if (b == 0) {
                    v.translation +=
                        (base->local[0].translation - reference->local[0].translation) * glm::vec3(1, 0, 1);
                }
                set_joint(layer, rig, b, d.time(i), v);
            }
    }
    const auto fitted = extra.slice(0, 1, last - first + 1);
    overlay_detail(d, layer, fitted, first, mask);
    d.layers.push_back(std::move(layer));
    validate(d);
}

float transition(Document& d, const CookedSkeletonAsset& skeleton, const AnimationClip& outgoing,
                 AnimationClip incoming, float start, float fade, glm::vec2 velocity, float turn, int mask,
                 const Extension& extra) {
    require(d.layers.size() < max_layers && within(start, 0, d.duration) && within(fade, .001f, 600) && mask >= -1
                && mask < int(std::size(groups)) && within(velocity.x, -50, 50) && within(velocity.y, -50, 50)
                && within(turn, -20, 20),
            "Invalid transition.");
    const auto rig = body(skeleton);
    auto a = outgoing;
    const auto prepare = [&](AnimationClip& c) {
        std::erase_if(c.tracks, [&](auto& t) {
            t.bone_index = rig.find_bone_index(t.bone_name);
            return t.bone_index < 0;
        });
        require(!c.tracks.empty() && index_motion_clip(rig, c),
                "Motion matching requires a body clip from 1/30 to 273 seconds.");
    };
    prepare(a);
    prepare(incoming);
    const auto frame = std::size_t(start / a.duration_seconds * float(a.motion_frames.size()));
    const auto& src = a.motion_frames[std::min(frame, a.motion_frames.size() - 1)];
    float best = std::numeric_limits<float>::max(), phase = 0;
    for (std::size_t i = 0; i < incoming.motion_frames.size(); ++i) {
        const auto& f = incoming.motion_frames[i];
        const float t = incoming.duration_seconds * float(i) / float(incoming.motion_frames.size());
        if (incoming.duration_seconds - t < fade) break;
        float score = 0;
        for (int j = 0; j < 2; ++j) {
            const float horizon = j == 0 ? .2f : .5f;
            const glm::vec2 heading(std::sin(horizon * turn), std::cos(horizon * turn));
            const auto p = f.feet[j] - src.feet[j], v = f.foot_velocities[j] - src.foot_velocities[j];
            const auto delta = f.trajectory[j].displacement - velocity * horizon;
            const auto dir = f.trajectory[j].facing - heading;
            score += glm::dot(p, p) + .015f * glm::dot(v, v) + glm::dot(delta, delta) + .5f * glm::dot(dir, dir);
        }
        if (score < best) {
            best = score;
            phase = t;
        }
    }
    require(best < std::numeric_limits<float>::max(), "Reduce the fade length.");
    // Fit only the incoming span to whole frames. A fractional new duration
    // would shift *every* existing key relative to the ruler after a match.
    const int first = d.frame(start);
    const double step = double(d.duration) / (d.count() - 1);
    const int n = std::max(1, int(std::round((incoming.duration_seconds - phase) / step)));
    if (first + n >= d.count()) {
        const float length = float(step * (first + n));
        const float rate = std::clamp(float(1.0 / step), 1.f, 480.f);
        check_length(length, rate);
        require(int(std::round(length * rate)) == first + n, "Check the outgoing clip frame rate.");
        d.duration = length;
        d.rate = rate;
        if (!d.contacts.empty()) d.contacts.resize(d.count(), '-');
        for (auto& l : d.layers)
            if (!l.contacts.empty()) l.contacts.resize(d.count(), '-');
    }
    start = d.time(first);
    const float end = d.time(first + n);
    const float blend_end = d.time(std::clamp(d.frame(start + fade), first + 1, first + n));
    Layer layer{"Match / " + incoming.name};
    set_weight(layer, start, 0);
    set_weight(layer, blend_end, 1);
    const auto pose = std::make_unique<SkeletonPose>();
    // Search against the cleaned output but align in layer space. The
    // active warp and IK passes will be applied once to the blended take.
    compose(d, rig, start, *pose);
    const auto origin = pose->local[0];
    sample_animation_clip(rig, incoming, phase, false, *pose);
    const auto initial = pose->local[0];
    const auto align = yaw_delta(initial.rotation, origin.rotation);
    const auto offset = (origin.translation - initial.translation) * glm::vec3(1, 0, 1);
    for (int i = 0; i <= n; ++i) {
        const float t = d.time(first + i);
        sample_animation_clip(rig, incoming, glm::mix(phase, incoming.duration_seconds, float(i) / float(n)), false,
                              *pose);
        auto& root = pose->local[0];
        root.translation = initial.translation + offset + align * (root.translation - initial.translation);
        root.rotation = align * root.rotation;
        for (int b = 0; b < joints; ++b)
            if (mask < 0 || group(b) == mask) set_joint(layer, rig, b, t, pose->local[b]);
    }
    const auto fitted = extra.slice(phase / incoming.duration_seconds, 1, n + 1);
    overlay_detail(d, layer, fitted, first, mask);
    if (mask < 0) {
        const float switch_at = (start + blend_end) * .5f;
        std::erase_if(d.events, [&](const auto& e) { return e.time_seconds >= switch_at; });
        for (auto e : incoming.events) {
            const float u = (e.time_seconds - phase) / (incoming.duration_seconds - phase);
            e.time_seconds = glm::mix(start, end, u);
            if (e.time_seconds >= switch_at) d.events.push_back(std::move(e));
        }
    }
    d.layers.push_back(std::move(layer));
    validate(d);
    return phase;
}
} // namespace nane::soma
