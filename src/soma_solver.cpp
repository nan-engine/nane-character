#include "soma_animation.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace nane::soma {
Ground ground(const Cleanup& c, glm::vec3 v) noexcept {
    Ground result{c.height + c.slope_x * v.x + c.slope_z * v.z, {c.slope_x, c.slope_z}};
    // Vertical ray through the sole. Overlapping stairs and ramps use
    // the highest surface, independent of the order in the inspector.
    for (const auto& p : c.platforms) {
        if (std::abs(v.x - p.center.x) > .5f * p.size.x || std::abs(v.z - p.center.z) > .5f * p.size.y) continue;
        if (const float h = p.height(v); h > result.height) result = {h, p.slope};
    }
    return result;
}
namespace {
using V = glm::vec3;
using Q = glm::quat;
constexpr V up{0, 1, 0};
constexpr Q identity{1, 0, 0, 0};
constexpr std::array<int, 2> ankles{24, 28};
V horizontal(V v) {
    return {v.x, 0, v.z};
}
V point(const SkeletonPose& p, int i) {
    return V(p.model_space[i][3]);
}
Q rotation(const SkeletonPose& p, int i) {
    return glm::normalize(glm::quat_cast(p.model_space[i]));
}
V limit(V v, float length) {
    const float size = glm::length(v);
    return size > length ? v * (length / size) : v;
}
Q between(V a, V b) {
    const auto axis = glm::cross(a, b);
    return glm::normalize(Q(1.f + glm::dot(a, b), axis));
}
V travel(const Cleanup& c, float t) {
    return {c.travel.x * t, 0, c.travel.y * t};
}

// Segment midpoints with symmetric mass fractions. The skull and trunk carry
// most of the mass. Decorative bones and face channels have no influence.
V center_of_mass(const SkeletonPose& p) {
    V sum = .10f * point(p, 0) + .40f * glm::mix(point(p, 0), point(p, 4), .54f) + .08f * point(p, 6);
    for (int b : {11, 17})
        sum += .03f * glm::mix(point(p, b), point(p, b + 1), .45f)
               + .02f * glm::mix(point(p, b + 1), point(p, b + 2), .6f);
    for (int b : {22, 26})
        sum += .10f * glm::mix(point(p, b), point(p, b + 1), .43f)
               + .045f * glm::mix(point(p, b + 1), point(p, b + 2), .43f) + .015f * point(p, b + 2);
    return sum;
}

struct Foot {
    float height{}, length{}, toe_height{};
    Q rest{identity};
    float clearance(const SkeletonPose& p, int b, const Cleanup& c, V ankle, Q orientation,
                    std::array<float, 2>* pads = nullptr) const {
        float lowest = 1e6f;
        // Sample heel, ball and toe pads including both edges on a bank.
        for (int i : {b, b + 1}) {
            const auto q = i == b ? orientation : orientation * p.local[i].rotation;
            const auto origin = i == b ? ankle : ankle + orientation * p.local[i].translation;
            for (float side : {-.23f, .23f})
                for (float reach : {i == b ? -.32f : 0.f, i == b ? .9f : .38f}) {
                    const V v = origin + q * V(side * length, i == b ? -height : -toe_height, reach * length);
                    const float gap = v.y - ground(c, v).height;
                    lowest = std::min(lowest, gap);
                    if (pads) {
                        auto& pad = (*pads)[i == b && reach < 0 ? 0 : 1];
                        pad = std::min(pad, gap);
                    }
                }
        }
        return lowest;
    }
};
struct Frame {
    std::array<BoneLocalTransform, joints> locals;
    std::array<float, 2> gap{};
    std::array<int, 2> contact{-1, -1};
    std::array<int, 2> manual{-1, -1};
    V shift{};
    void store(const SkeletonPose& p) { std::copy_n(p.local.begin(), joints, locals.begin()); }
    void load(const CookedSkeletonAsset& rig, SkeletonPose& p) const {
        p.bone_count = joints;
        std::copy(locals.begin(), locals.end(), p.local.begin());
        compute_model_space_pose(rig, p);
    }
};
struct Target {
    V destination{}, pole{};
    Q align{identity};
    bool active{}, orient{};
    float pole_weight{};
};
using Targets = std::array<Target, 4>;

V overreach(const SkeletonPose& p, int b, V target) {
    if (glm::distance(target, point(p, b)) <= epsilon) return {};
    const auto origin = point(p, b - 2), mid = point(p, b - 1);
    const auto reach = glm::length(mid - origin) + glm::length(point(p, b) - mid);
    const auto v = target - origin;
    return v - limit(v, reach * .999f);
}
void swivel(const CookedSkeletonAsset& rig, SkeletonPose& p, int b, V a, V delta, float cap) {
    const V arm = a - point(p, b);
    const V axis = glm::cross(arm, delta);
    const float length = glm::length(axis);
    if (length < epsilon) return;
    const auto angle = std::min(cap, length / std::max(.0001f, glm::dot(arm, arm)));
    const auto parent = rotation(p, rig.bones[b].parent_index);
    p.local[b].rotation =
        glm::normalize(glm::conjugate(parent) * glm::angleAxis(angle, axis / length) * rotation(p, b));
    compute_model_space_pose(rig, p);
}
// Solve all goals in one pose. Distribute residual reach into the clavicles,
// shared spine and pelvis first, then solve the four exact limb triangles.
// Unreachable constraints leave a measurable residual instead of stretching.
float solve(const CookedSkeletonAsset& rig, SkeletonPose& p, Targets& goals, float pull) {
    const auto origin = p.local[0].translation;
    const auto source_heading = p.local[0].rotation;
    for (int k = 0; k < 5 && pull > epsilon; ++k) {
        V correction{};
        float weight = 0;
        for (int j = 0; j < 4; ++j)
            if (goals[j].active) {
                const int b = ends[j];
                auto miss = overreach(p, b, goals[j].destination);
                if (j < 2 && glm::length(miss) > epsilon) {
                    swivel(rig, p, b - 3, point(p, b - 2), miss * (.45f * pull), .075f * pull);
                    for (int spine : {3, 2, 1}) {
                        miss = overreach(p, b, goals[j].destination);
                        swivel(rig, p, spine, point(p, b - 2), miss * (.35f * pull), .04f * pull);
                    }
                    miss = overreach(p, b, goals[j].destination);
                }
                const float w = j < 2 ? 1.f : 3.f;
                correction += w * miss;
                if (glm::length(miss) > epsilon) weight += w;
            }
        if (weight == 0) break;
        p.local[0].translation =
            origin + limit(p.local[0].translation - origin + correction * (pull / weight), .35f * pull);
        compute_model_space_pose(rig, p);
    }
    float worst = 0;
    for (int j = 0; j < 4; ++j)
        if (goals[j].active) {
            const auto& g = goals[j];
            const int b = ends[j];
            const auto a = point(p, b - 2), mid = point(p, b - 1), tip = point(p, b);
            V pole{};
            {
                const V axis = tip - a;
                pole = mid - a - axis * (glm::dot(mid - a, axis) / std::max(.000001f, glm::dot(axis, axis)));
                const auto fallback = source_heading * (j < 2 ? V(0, -1, -.25f) : V(0, 0, 1));
                if (glm::length(pole) < .012f) pole += fallback * (.012f - glm::length(pole));
            }
            if (glm::distance(mid, a) > .0002f && glm::distance(mid, tip) > .0002f
                && glm::distance(tip, g.destination) > .00001f)
                solve_two_bone_ik(p, rig, b - 2, b - 1, b, g.destination, pole, 1.f);
            // Swivel around the solved shoulder-to-wrist or hip-to-ankle
            // axis. The pole must also work when the tip is already pinned.
            if (g.pole_weight > epsilon && glm::length(g.pole) > epsilon) {
                auto axis = point(p, b) - a;
                if (glm::length(axis) > epsilon) {
                    axis = glm::normalize(axis);
                    auto from = point(p, b - 1) - a;
                    from -= axis * glm::dot(from, axis);
                    const auto to = g.pole - axis * glm::dot(g.pole, axis);
                    if (glm::length(from) > epsilon && glm::length(to) > epsilon) {
                        const float angle = std::atan2(glm::dot(axis, glm::cross(from, to)), glm::dot(from, to));
                        const auto parent = rotation(p, rig.bones[b - 2].parent_index);
                        const auto q = glm::angleAxis(angle * g.pole_weight, axis);
                        p.local[b - 2].rotation = glm::normalize(glm::conjugate(parent) * q * rotation(p, b - 2));
                        compute_model_space_pose(rig, p);
                    }
                }
            }
            if (g.orient) {
                p.local[b].rotation = glm::normalize(glm::conjugate(rotation(p, b - 1)) * g.align);
                compute_model_space_pose(rig, p);
            }
            worst = std::max(worst, glm::distance(point(p, b), g.destination));
        }
    return worst;
}

void user_goals(const Document& d, float t, const SkeletonPose& p, Targets& targets) {
    const bool solo = std::ranges::any_of(d.layers, &Layer::solo);
    for (const auto& l : d.layers) {
        if (l.mute || (solo && !l.solo) || l.goals.empty()) continue;
        for (const auto& goal : l.goals) {
            const float away = std::max({0.f, goal.begin - t, t - goal.end});
            if (away > goal.fade) continue;
            float w = l.weight * envelope(l, t) * goal.weight;
            if (away > 0) w *= 1.f - glm::smoothstep(0.f, goal.fade, away);
            if (w < epsilon) continue;
            const auto index = std::ranges::find(ends, goal.joint) - ends.begin();
            auto& g = targets.at(index);
            g.destination =
                glm::mix(g.active ? g.destination : point(p, goal.joint), position(goal, t, l.interpolation), w);
            g.active = true;
            g.pole = goal.pole;
            g.pole_weight = w;
            if (goal.hold_rotation) {
                g.align = glm::normalize(glm::slerp(g.orient ? g.align : rotation(p, goal.joint),
                                                    orientation(goal, t, l.interpolation), w));
                g.orient = true;
            }
        }
    }
}

void compose_contacts(const Document& d, Result& out) {
    if (!has_contacts(d)) return;
    const auto n = d.count();
    const bool solo = std::ranges::any_of(d.layers, &Layer::solo);
    out.recorded = d.contacts;
    if (out.recorded.empty()) out.recorded.resize(n, '-');
    // A heel strike is discrete. Follow the dominant full-body layer
    // at each frame, falling back to detection for unlabelled samples.
    for (const auto& layer : d.layers) {
        if (layer.contacts.empty() || layer.mute || layer.additive || (solo && !layer.solo)) continue;
        for (int i = 0; i < n; ++i)
            if (layer.weight * envelope(layer, d.time(i)) >= .5f) out.recorded[i] = layer.contacts[i];
    }
    for (int bit = 0; bit < 4; ++bit) {
        int first = -1;
        for (int i = 0; i <= n; ++i) {
            const int mask = i < n ? contact_bits(out.recorded[i]) : 0;
            const bool present = mask > 0 && (mask & (1 << bit));
            if (present && first < 0) first = i;
            if (!present && first >= 0) {
                out.markers.push_back({bit, first, i - 1});
                first = -1;
            }
        }
    }
}
void detect(const Document& d, std::vector<Frame>& frames, Result& out) {
    compose_contacts(d, out);
    const auto& c = d.cleanup;
    const int n = d.count();
    const float dt = d.duration / float(n - 1);
    for (const auto& edit : d.contact_edits)
        for (int i = edit.first; i <= edit.last; ++i)
            frames[i].manual[edit.foot] = int(edit.planted);
    for (int f = 0; f < 2; ++f) {
        int start = -1;
        for (int i = 0; i <= n; ++i) {
            bool touching = false;
            if (i < n) {
                const auto foot = out.samples[i].feet[f];
                const auto speed = [&](int other) { return glm::distance(foot, out.samples[other].feet[f]) / dt; };
                const float v = std::min(i > 0 ? speed(i - 1) : 1e6f, i + 1 < n ? speed(i + 1) : 1e6f);
                touching = frames[i].gap[f] <= c.clearance && v <= c.speed;
                if (c.contact_mode && !out.recorded.empty()) {
                    const int bits = contact_bits(out.recorded[i]);
                    if (bits >= 0) touching = ((bits >> (2 * f)) & 3) != 0 && (c.contact_mode == 1 || touching);
                }
                if (frames[i].manual[f] != -1) touching = frames[i].manual[f] == 1;
            }
            if (touching && start < 0) start = i;
            if (!touching && start >= 0) {
                if (i - start >= 2 || frames[start].manual[f] == 1
                    || (c.contact_mode == 1 && contact_bits(out.recorded[start]) >= 0)) {
                    const int index = int(out.contacts.size());
                    V anchor{};
                    for (int k = start; k < i; ++k) {
                        frames[k].contact[f] = index;
                        anchor += out.samples[k].feet[f];
                    }
                    out.contacts.push_back({f, start, i - 1, anchor / float(i - start)});
                }
                start = -1;
            }
        }
    }
}
V support_error(const Sample& s, const Frame& frame) {
    const int first = frame.contact[0] >= 0 ? 0 : 1;
    const int last = frame.contact[1] >= 0 ? 1 : 0;
    const V a = horizontal(s.feet[first]), ab = horizontal(s.feet[last]) - a;
    const auto projected = horizontal(s.center) - a;
    const auto k = glm::clamp(glm::dot(projected, ab) / std::max(glm::dot(ab, ab), .000001f), 0.f, 1.f);
    const auto error = ab * k - projected;
    return error - limit(error, .085f);
}
Report measure(const Document& d, const std::vector<Frame>& frames, std::vector<Sample>& samples) {
    Report r;
    const float dt = d.duration / float(d.count() - 1);
    for (int i = 0; i < d.count(); ++i) {
        auto& s = samples[i];
        const auto& ids = frames[i].contact;
        s.slide = s.unsupported = s.gravity_error = 0;
        if (ids[0] >= 0 || ids[1] >= 0) {
            ++r.planted;
            if (i)
                for (int j = 0; j < 2; ++j)
                    if (ids[j] >= 0 && ids[j] == frames[i - 1].contact[j])
                        s.slide =
                            std::max(s.slide, glm::length(horizontal(s.feet[j] - samples[i - 1].feet[j])) / dt);
            s.unsupported = glm::length(support_error(s, frames[i]));
        } else if (std::min(frames[i].gap[0], frames[i].gap[1]) > d.cleanup.clearance) {
            ++r.airborne;
            if (i > 0 && i + 1 < d.count())
                s.gravity_error = glm::length(
                    (samples[i - 1].center + samples[i + 1].center - 2.f * s.center) / (dt * dt) + up * 9.81f);
        }
        if (s.slide > r.slide) r.slide_frame = i;
        if (s.penetration > r.penetration) r.penetration_frame = i;
        if (s.unsupported > r.unsupported) r.unsupported_frame = i;
        if (s.gravity_error > r.gravity_error) r.gravity_frame = i;
        if (s.target_error > r.target_error) r.target_frame = i;
        r.slide = std::max(r.slide, s.slide);
        r.penetration = std::max(r.penetration, s.penetration);
        r.unsupported = std::max(r.unsupported, s.unsupported);
        r.gravity_error = std::max(r.gravity_error, s.gravity_error);
        r.target_error = std::max(r.target_error, s.target_error);
    }
    return r;
}

void physical_offsets(const Document& d, std::vector<Frame>& frames, const Result& out) {
    const auto& c = d.cleanup;
    if (!c.enabled) return;
    const int n = d.count();
    const float dt = d.duration / float(n - 1);
    int takeoff = -1;
    for (int i = 0; i < n; ++i) {
        const auto& f = frames[i];
        const auto& s = out.samples[i];
        if (f.contact[0] >= 0 || f.contact[1] >= 0) {
            // The static support test is meaningful only for slow movement.
            const auto speed = glm::length(horizontal(out.samples[std::min(i + 1, n - 1)].center
                                                      - out.samples[std::max(i - 1, 0)].center))
                               / ((i > 0 && i + 1 < n ? 2.f : 1.f) * dt);
            frames[i].shift =
                limit(support_error(s, f), .18f) * (c.balance * (1.f - glm::smoothstep(.1f, 1.f, speed)));
            if (takeoff >= 0 && i > takeoff + 2 && (i - takeoff) * dt <= 1.5f) {
                const float duration = float(i - takeoff) * dt;
                for (int k = takeoff + 1; k < i; ++k) {
                    const float time = float(k - takeoff) * dt;
                    const V arc = glm::mix(out.samples[takeoff].center, s.center, time / duration)
                                  + up * (4.905f * time * (duration - time));
                    frames[k].shift = c.flight * limit(arc - out.samples[k].center, .5f);
                }
            }
            takeoff = i;
        } else if (std::min(f.gap[0], f.gap[1]) <= c.clearance)
            takeoff = -1;
    }
    // A takeoff/landing is a fixed boundary of the ballistic solve. Never
    // blend the airborne correction into either of those support poses.
    V previous = frames.front().shift;
    const auto grounded = [&](int i) { return frames[i].contact[0] >= 0 || frames[i].contact[1] >= 0; };
    for (int i = 1; i + 1 < n; ++i) {
        const auto current = frames[i].shift;
        if (grounded(i) && grounded(i - 1) && grounded(i + 1))
            frames[i].shift = (previous + current * 2.f + frames[i + 1].shift) * .25f;
        previous = current;
    }
}

void smooth_motion(std::vector<Frame>& frames, float weight) {
    if (weight <= 0) return;
    auto previous = frames.front().locals;
    for (std::size_t i = 1; i + 1 < frames.size(); ++i) {
        auto& current = frames[i].locals;
        const auto& next = frames[i + 1].locals;
        const auto keep = current;
        current[0].translation =
            glm::mix(current[0].translation, (previous[0].translation + next[0].translation) * .5f, weight * .5f);
        for (int j = 0; j < joints; ++j) {
            if (j >= 7 && j <= 9) continue;
            const auto q = glm::slerp(previous[j].rotation, next[j].rotation, .5f);
            current[j].rotation = glm::normalize(glm::slerp(current[j].rotation, q, weight * .5f));
        }
        previous = keep;
    }
}
void read_sample(Sample& sample, const SkeletonPose& p, const std::array<Foot, 2>& feet, const Cleanup& c, V drift,
                 std::array<float, 2>& gap) {
    sample.center = center_of_mass(p) + drift;
    sample.root = point(p, 0);
    for (int f = 0; f < 2; ++f) {
        const auto b = ankles[f];
        sample.feet[f] = point(p, b) + drift;
        gap[f] = feet[f].clearance(p, b, c, sample.feet[f], rotation(p, b));
    }
    sample.penetration = std::max({0.f, -gap[0], -gap[1]});
}
} // namespace

Result bake(const Document& d, const CookedSkeletonAsset& skeleton, const AnimationClip& source,
            std::span<const TimeEdit> extra_timing) {
    validate(d);
    const auto rig = body(skeleton);
    Result out;
    auto& clip = out.clip;
    clip.duration_seconds = d.duration;
    clip.ticks_per_second = d.rate;
    clip.looping = d.loop;
    clip.events = d.events;
    clip.name = source.name;
    const auto n = d.count();
    const bool full = has_detail(d);
    if (full) out.extension.rotations.resize(n);
    out.extension.contacts.resize(n, '0');
    auto scratch = std::make_unique<SkeletonPose>();
    auto& p = *scratch;
    set_bind_pose(rig, p);
    compute_model_space_pose(rig, p);
    std::array<Foot, 2> feet;
    for (int f = 0; f < 2; ++f) {
        const int b = ankles[f];
        feet[f] = {point(p, b).y, glm::length(point(p, b + 1) - point(p, b)), point(p, b + 1).y, rotation(p, b)};
    }
    std::vector<Frame> frames(n);
    out.samples.resize(n);
    for (int i = 0; i < n; ++i) {
        compose(d, rig, d.time(i), p);
        frames[i].store(p);
    }
    const auto& c = d.cleanup;
    if (c.enabled) smooth_motion(frames, c.smooth);
    const auto& warp = d.warp;
    if (warp.enabled) {
        const int k = d.frame(warp.end);
        const auto center = frames[k].locals[0].translation;
        for (int i = 0; i < n; ++i) {
            const float u = glm::smoothstep(warp.begin, warp.end, d.time(i));
            const auto q = glm::angleAxis(glm::radians(warp.yaw) * u, up);
            auto& root = frames[i].locals[0];
            root.translation = glm::mix(center, warp.target, u) + q * (root.translation - center);
            root.rotation = glm::normalize(q * root.rotation);
        }
    }
    for (int i = 0; i < n; ++i) {
        frames[i].load(rig, p);
        read_sample(out.samples[i], p, feet, c, travel(c, d.time(i)), frames[i].gap);
    }
    detect(d, frames, out);
    out.before = measure(d, frames, out.samples);
    physical_offsets(d, frames, out);
    // Fade into and out of the detected stance, keeping the anchor fully
    // locked on every contact frame. Do not bridge two independent steps.
    struct Plant {
        int id{-1};
        float amount{};
    };
    std::vector<std::array<Plant, 2>> plants(n);
    const int ease = std::max(1, int(std::round(.09f * d.rate)));
    for (int id = 0; id < int(out.contacts.size()); ++id) {
        const auto& contact = out.contacts[id];
        for (int i = std::max(0, contact.first - ease); i <= std::min(n - 1, contact.last + ease); ++i) {
            if (frames[i].manual[contact.foot] == 0) continue;
            const float away = float(std::max({0, contact.first - i, i - contact.last}));
            const float amount = 1.f - glm::smoothstep(0.f, float(ease), away);
            auto& plant = plants[i][contact.foot];
            if (amount > plant.amount) plant = {id, amount};
        }
    }
    for (int b = 0; b < joints; ++b) {
        auto& track = clip.tracks.emplace_back();
        track.bone_name = rig.bones[b].name;
        track.bone_index = b;
        track.rotations.reserve(n);
    }
    for (int i = 0; i < n; ++i) {
        const auto& frame = frames[i];
        const float time = d.time(i);
        if (full) out.extension.rotations[i] = detail_pose(d, time);
        const auto drift = travel(c, time);
        frame.load(rig, p);
        Targets targets{};
        if (c.enabled)
            for (int f = 0; f < 2; ++f) {
                const int b = ankles[f];
                const auto [id, amount] = plants[i][f];
                const bool stance = id >= 0;
                if (!stance && (frame.gap[f] >= 0 || c.placement == 0)) continue;
                if (stance && c.placement == 0 && c.lock == 0 && c.balance == 0) continue;
                auto& goal = targets[2 + f];
                goal.active = true;
                auto to = point(p, b) + drift;
                Q q = rotation(p, b);
                if (stance) {
                    const auto& contact = out.contacts[id];
                    to += horizontal(contact.anchor - to) * (c.lock * amount);
                    const auto relative = q * glm::conjugate(feet[f].rest);
                    const auto forward = relative * V(0, 0, 1);
                    const auto slope = ground(c, to + .45f * (q * p.local[b + 1].translation)).slope;
                    const V normal = glm::normalize(V(-slope.x, 1, -slope.y));
                    const Q flat =
                        between(up, normal) * glm::angleAxis(std::atan2(forward.x, forward.z), up) * feet[f].rest;
                    q = glm::slerp(q, flat, c.placement * amount);
                    // A toe can flex independently even after the ankle is level.
                    // Place the lowest actual pad, not the ankle's rest height.
                    const float gap = feet[f].clearance(p, b, c, to, q);
                    to.y -= gap * c.placement * (gap > 0 ? amount : 1.f);
                } else
                    to.y -= frame.gap[f] * c.placement;
                goal.destination = to - drift;
                goal.align = q;
                goal.orient = true;
            }
        p.local[0].translation += frame.shift;
        compute_model_space_pose(rig, p);
        user_goals(d, time, p, targets);
        auto& s = out.samples[i];
        if (std::ranges::any_of(targets, &Target::active)) s.target_error = solve(rig, p, targets, c.pull);
        // Pelvis pull on a planted limb can move the opposite, unpinned
        // swing foot below the floor. Project that foot after the body pass
        // without feeding a second correction back into the locked limb.
        if (c.enabled && c.placement > 0) {
            Targets free_feet{};
            for (int f = 0; f < 2; ++f) {
                if (targets[f + 2].active) continue;
                const int b = ankles[f];
                const float gap = feet[f].clearance(p, b, c, point(p, b) + drift, rotation(p, b));
                if (gap >= -epsilon) continue;
                auto& foot = free_feet[f + 2];
                foot.active = foot.orient = true;
                foot.destination = point(p, b) - up * (gap * c.placement);
                foot.align = rotation(p, b);
            }
            if (free_feet[2].active || free_feet[3].active)
                s.target_error = std::max(s.target_error, solve(rig, p, free_feet, 0.f));
        }
        std::array<float, 2> gaps;
        read_sample(s, p, feet, c, drift, gaps);
        int mask = 0;
        for (int f = 0; f < 2; ++f) {
            if (frame.contact[f] < 0) continue;
            const int recorded = out.recorded.empty() ? -1 : contact_bits(out.recorded[i]);
            int bits = 0;
            if (c.contact_mode && recorded >= 0 && frame.manual[f] < 0)
                bits = (recorded >> (2 * f)) & 3;
            else {
                std::array<float, 2> pads{1e6f, 1e6f};
                feet[f].clearance(p, ankles[f], c, s.feet[f], rotation(p, ankles[f]), &pads);
                bits = (pads[0] <= c.clearance ? 1 : 0) | (pads[1] <= c.clearance ? 2 : 0);
                if (!bits) bits = pads[0] < pads[1] ? 1 : 2;
            }
            mask |= bits << (2 * f);
        }
        out.extension.contacts[i] = "0123456789abcdef"[mask];
        for (int b = 0; b < joints; ++b) {
            const auto& v = p.local[b];
            auto& tr = clip.tracks[b];
            if (!std::isfinite(glm::dot(v.rotation, v.rotation)) || !std::isfinite(glm::length(v.translation)))
                throw std::runtime_error("Invalid pose. Check the SOMA bind and joint lengths.");
            tr.rotations.push_back({time, v.rotation});
            const auto append = [&](auto& keys, V value, V rest) {
                if (value == rest && keys.empty()) return;
                if (keys.empty() && i) {
                    keys.push_back(Vec3Key{0, rest});
                    if (i > 1) keys.push_back(Vec3Key{d.time(i - 1), rest});
                }
                keys.push_back(Vec3Key{time, value});
            };
            append(tr.translations, v.translation, rig.bones[b].local_bind_translation);
            append(tr.scales, v.scale, rig.bones[b].local_bind_scale);
        }
    }
    out.after = measure(d, frames, out.samples);
    for (const auto& t : source.tracks) {
        const int index = skeleton.find_bone_index(t.bone_name);
        if (index >= joints) {
            clip.tracks.push_back(t);
            clip.tracks.back().bone_index = index;
            for (const auto& edit : extra_timing)
                edit.apply(clip.tracks.back());
        }
    }
    if (full) apply_detail(clip, skeleton, out.extension.rotations);
    out.seam = measure_seam(out);
    return out;
}
} // namespace nane::soma
