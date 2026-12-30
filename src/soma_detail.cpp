#include "soma_animation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace nane::soma {
namespace {
// SOMA's four rotating finger joints start at the metacarpal. GNM uses
// three rotating joints from the knuckle plus a terminal marker.
constexpr const char* mapped[]{"",
                               "left_hand_thumb_1",
                               "left_hand_thumb_2",
                               "left_hand_thumb_3",
                               "",
                               "left_hand_index_1",
                               "left_hand_index_2",
                               "left_hand_index_3",
                               "left_hand_index_4",
                               "",
                               "left_hand_middle_1",
                               "left_hand_middle_2",
                               "left_hand_middle_3",
                               "",
                               "left_hand_ring_1",
                               "left_hand_ring_2",
                               "left_hand_ring_3",
                               "left_hand_ring_4",
                               "",
                               "left_hand_pinky_1",
                               "left_hand_pinky_2",
                               "left_hand_pinky_3",
                               "left_hand_pinky_4",
                               "right_hand_thumb_1",
                               "right_hand_thumb_2",
                               "right_hand_thumb_3",
                               "",
                               "right_hand_index_1",
                               "right_hand_index_2",
                               "right_hand_index_3",
                               "right_hand_index_4",
                               "",
                               "right_hand_middle_1",
                               "right_hand_middle_2",
                               "right_hand_middle_3",
                               "",
                               "right_hand_ring_1",
                               "right_hand_ring_2",
                               "right_hand_ring_3",
                               "right_hand_ring_4",
                               "",
                               "right_hand_pinky_1",
                               "right_hand_pinky_2",
                               "right_hand_pinky_3",
                               "right_hand_pinky_4",
                               "",
                               ""};
static_assert(std::size(mapped) == detail_joints);
using DiskFrame = std::array<float, 4 * std::size_t(detail_joints)>;
void expect(bool ok) {
    if (!ok) throw std::runtime_error("Invalid or missing SOMA-77 detail samples.");
}
bool valid(glm::quat q) {
    return std::abs(glm::dot(q, q) - 1.f) < .001f;
}
DiskFrame pack_frame(const DetailFrame& frame) {
    DiskFrame data{};
    for (std::size_t i = 0; i < frame.size(); ++i) {
        const auto q = frame[i];
        expect(valid(q));
        data[4 * i] = q.x;
        data[4 * i + 1] = q.y;
        data[4 * i + 2] = q.z;
        data[4 * i + 3] = q.w;
    }
    return data;
}
DetailFrame unpack_frame(const DiskFrame& data) {
    DetailFrame frame{};
    for (std::size_t i = 0; i < frame.size(); ++i) {
        frame[i] = {data[4 * i + 3], data[4 * i], data[4 * i + 1], data[4 * i + 2]};
        expect(valid(frame[i]));
    }
    return frame;
}
glm::quat basis(const CookedSkeletonAsset& rig, int b, int render_joint) {
    if (rig.bones[render_joint].name == joint_name(b)) return {1, 0, 0, 0};
    // GNM Body aligns the forearm, hand and all its descendants together.
    // Conjugate the finger's T-pose rotation into that same lowered bind.
    const bool left = b < 53;
    const auto& offset = rig.bones[left ? 12 : 18].local_bind_translation;
    const auto angle = std::atan2(-offset.y, std::abs(offset.x)) * (left ? 1.f : -1.f);
    return glm::angleAxis(angle, glm::vec3(0, 0, 1));
}
} // namespace

int contact_bits(char label) noexcept {
    return label >= '0' && label <= '9' ? label - '0' : label >= 'a' && label <= 'f' ? label - 'a' + 10 : -1;
}
Extension Extension::slice(float begin, float end, int count) const {
    if (rotations.empty() && contacts.empty()) return {};
    expect(count >= 2 && count <= max_frames && begin >= 0 && end >= begin && end <= 1
           && rotations.size() <= max_frames && contacts.size() <= max_frames);
    Extension result;
    if (!rotations.empty()) result.rotations.resize(count);
    if (!contacts.empty()) result.contacts.resize(count);
    for (int i = 0; i < count; ++i) {
        const double u = std::lerp(double(begin), double(end), double(i) / (count - 1));
        if (!contacts.empty())
            result.contacts[i] = contacts.at(std::size_t(std::round(u * double(contacts.size() - 1))));
        if (rotations.empty()) continue;
        const double t = u * double(rotations.size() - 1);
        const auto left = std::size_t(t);
        const auto right = std::min(left + 1, rotations.size() - 1);
        const auto phase = float(t - double(left));
        if (phase < epsilon)
            result.rotations[i] = rotations[left];
        else if (phase > 1.f - epsilon)
            result.rotations[i] = rotations[right];
        else
            for (int j = 0; j < detail_joints; ++j)
                result.rotations[i][j] = glm::normalize(glm::slerp(rotations[left][j], rotations[right][j], phase));
    }
    return result;
}

std::vector<DetailFrame> read_detail(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    const auto length = std::streamoff(stream.tellg());
    constexpr auto stride = std::streamoff(sizeof(DiskFrame));
    expect(length >= 2 * stride && length <= max_frames * stride && length % stride == 0);
    stream.seekg(0);
    std::vector<DetailFrame> frames(static_cast<std::size_t>(length / stride));
    DiskFrame xyzw{};
    for (auto& frame : frames) {
        stream.read(reinterpret_cast<char*>(xyzw.data()), sizeof(xyzw));
        expect(stream.good());
        frame = unpack_frame(xyzw);
    }
    return frames;
}
void write_detail(const std::filesystem::path& file, std::span<const DetailFrame> frames) {
    expect(frames.size() >= 2 && frames.size() <= max_frames);
    std::ofstream stream(file, std::ios::binary);
    for (const auto& frame : frames) {
        const auto xyzw = pack_frame(frame);
        stream.write(reinterpret_cast<const char*>(xyzw.data()), sizeof(xyzw));
    }
    stream.close();
    if (!stream) throw std::runtime_error("Cannot write the SOMA-77 detail samples.");
}

// Preserve every f32 bit, including joints without a render bone. The Dev
// importer accepts author-only documents but ignores loose .f32 payloads.
std::string encode_detail_hex(std::span<const DetailFrame> frames) {
    static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
    expect(frames.size() >= 2 && frames.size() <= max_frames);
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(frames.size() * 2 * sizeof(DiskFrame));
    for (const auto& frame : frames) {
        const auto bytes = std::bit_cast<std::array<unsigned char, sizeof(DiskFrame)>>(pack_frame(frame));
        for (auto b : bytes) {
            hex.push_back(digits[b >> 4]);
            hex.push_back(digits[b & 15]);
        }
    }
    return hex;
}

std::vector<DetailFrame> decode_detail_hex(std::string_view hex) {
    constexpr auto stride = 2 * sizeof(DiskFrame);
    expect(hex.size() >= 2 * stride && hex.size() <= max_frames * stride && hex.size() % stride == 0);
    std::vector<DetailFrame> frames(hex.size() / stride);
    for (auto& frame : frames) {
        std::array<unsigned char, sizeof(DiskFrame)> bytes{};
        for (auto& b : bytes) {
            const int hi = contact_bits(hex[0]), lo = contact_bits(hex[1]);
            expect(hi >= 0 && lo >= 0);
            b = static_cast<unsigned char>((hi << 4) | lo);
            hex.remove_prefix(2);
        }
        frame = unpack_frame(std::bit_cast<DiskFrame>(bytes));
    }
    return frames;
}

int detail_bone(const CookedSkeletonAsset& rig, int b) noexcept {
    if (b < joints || b >= full_joints) return -1;
    const auto direct = rig.find_bone_index(joint_name(b));
    if (direct >= joints) return direct;
    const auto name = std::string_view(mapped[b - joints]);
    if (name.empty()) return -1;
    const int id = rig.find_bone_index(name);
    if (id < joints) return -1;
    int parent = b < 53 ? 13 : 19;
    if (name.back() != '1') {
        if (b <= joints) return -1;
        parent = rig.find_bone_index(mapped[b - joints - 1]);
    }
    return parent >= 0 && rig.bones[id].parent_index == parent ? id : -1;
}
void apply_detail(AnimationClip& clip, const CookedSkeletonAsset& rig, std::span<const DetailFrame> frames) {
    if (frames.empty()) return;
    expect(supported(rig) && frames.size() >= 2 && frames.size() <= max_frames);
    for (int b = joints; b < full_joints; ++b) {
        const int id = detail_bone(rig, b);
        if (id < 0) continue;
        const auto c = basis(rig, b, id);
        const auto& bone = rig.bones[id];
        const bool fold = bone.name != joint_name(b)
                          && (b == 35 || b == 40 || b == 44 || b == 49 || b == 57 || b == 62 || b == 66 || b == 71);
        auto track = std::ranges::find(clip.tracks, bone.name, &BoneAnimationTrack::bone_name);
        auto& t = track == clip.tracks.end() ? clip.tracks.emplace_back(BoneAnimationTrack{bone.name, id}) : *track;
        t.rotations.clear();
        t.rotations.reserve(frames.size());
        for (std::size_t i = 0; i < frames.size(); ++i) {
            auto q = frames[i][b - joints];
            if (fold) q = frames[i][b - joints - 1] * q;
            const auto rotation = glm::normalize(bone.local_bind_rotation * glm::conjugate(c) * q * c);
            const float time = float(double(clip.duration_seconds) * double(i) / double(frames.size() - 1));
            t.rotations.push_back({time, rotation});
        }
    }
}
std::vector<DetailFrame> recover_detail(const AnimationClip& clip, const CookedSkeletonAsset& rig) {
    // A standalone native bake can lack its source sidecar. Recover every
    // mapped finger rotation. Combined metacarpals cannot be separated.
    struct Map {
        int bone, slot;
        glm::quat basis, inverse_bind;
    };
    std::vector<Map> mapped_bones;
    if (!supported(rig)) return {};
    for (int b = joints; b < full_joints; ++b) {
        const int id = detail_bone(rig, b);
        if (id < 0) continue;
        const auto& bone = rig.bones[id];
        const auto track = std::ranges::find(clip.tracks, bone.name, &BoneAnimationTrack::bone_name);
        if (track == clip.tracks.end() || track->rotations.empty()) continue;
        mapped_bones.push_back({id, b - joints, basis(rig, b, id), glm::conjugate(bone.local_bind_rotation)});
    }
    if (mapped_bones.empty()) return {};
    const auto n = std::round(clip.ticks_per_second * clip.duration_seconds);
    if (!(n >= 1 && n < max_frames)) return {};
    std::vector<DetailFrame> result(std::size_t(n) + 1);
    auto pose = std::make_unique<SkeletonPose>();
    for (int i = 0; i <= int(n); ++i) {
        sample_animation_clip(rig, clip, clip.duration_seconds * (float(i) / n), false, *pose);
        auto& frame = result[i];
        frame.fill(glm::quat(1, 0, 0, 0));
        for (const auto& map : mapped_bones) {
            const auto q = map.inverse_bind * pose->local[map.bone].rotation;
            frame[map.slot] = glm::normalize(map.basis * q * glm::conjugate(map.basis));
        }
    }
    return result;
}
bool has_detail(const Document& d) noexcept {
    if (d.full) return true;
    for (const auto& layer : d.layers)
        for (const auto& t : layer.tracks)
            if (t.bone_index >= joints) return true;
    return false;
}
void split_detail(Document& d, std::span<const DetailFrame> frames) {
    expect(frames.size() == std::size_t(d.count()));
    d.full = true;
    const auto base = d.layers.size();
    for (auto title : {"Left fingers", "Right fingers", "End joints"})
        d.layers.push_back(Layer{title});
    for (int b = joints; b < full_joints; ++b) {
        auto& layer = d.layers.at(base + (b == 30 || b >= 75 ? 2 : b < 53 ? 0 : 1));
        auto& t = layer.tracks.emplace_back(BoneAnimationTrack{joint_name(b), b});
        t.rotations.reserve(frames.size());
        for (int i = 0; i < d.count(); ++i)
            t.rotations.push_back({d.time(i), frames[i][b - joints]});
    }
}

void grip(Layer& layer, const CookedSkeletonAsset& rig, int side, float time, float close, float spread) {
    if ((side != 0 && side != 1) || !(close >= 0 && close <= 1 && spread >= -1 && spread <= 1))
        throw std::runtime_error("Choose a hand, grip from 0 to 1, and spread from -1 to 1.");
    const float sign = side == 0 ? 1.f : -1.f;
    const auto rotate = [](float degrees, glm::vec3 axis) { return glm::angleAxis(glm::radians(degrees), axis); };
    const auto key = [&](int index, float bend, float fan, float roll) {
        BoneLocalTransform value;
        value.rotation = rotate(sign * fan, {0, 1, 0}) * rotate(-sign * bend, {0, 0, 1}) * rotate(roll, {1, 0, 0});
        set_joint(layer, rig, index + 22 * side, time, value);
    };
    key(31, 22 * close, 32 * close - 12 * spread, -34 * close);
    key(32, 32 * close, 12 * close, 0);
    key(33, 38 * close, 0, 0);
    constexpr int starts[]{34, 39, 43, 48};
    for (int finger = 0; finger < 4; ++finger) {
        const int i = starts[finger];
        key(i, close * (3 + 2 * finger), spread * (finger - 1.3f) * 8.f, 0);
        key(i + 1, close * (66 + 4 * finger), 0, 0);
        key(i + 2, close * 86.f, 0, 0);
        key(i + 3, close * 53.f, 0, 0);
    }
}
} // namespace nane::soma
