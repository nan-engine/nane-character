#pragma once

#include "skeletal_animation.hpp"
#include <nlohmann/json_fwd.hpp>
#include <span>

namespace nane::soma {

// Studio uses the body prefix followed by the remaining SOMA-77 joints
// in source order. Detail indices are independent of the render skeleton.
inline constexpr int joints = 30;
inline constexpr int full_joints = 77;
inline constexpr int detail_joints = full_joints - joints;
using DetailFrame = std::array<glm::quat, detail_joints>;
struct Extension {
    std::vector<DetailFrame> rotations;
    std::string contacts; // One hex digit per sample, left heel/toe then right heel/toe.
    Extension slice(float begin, float end, int count) const;
};
const char* joint_name(int b);
int joint_index(std::string_view name) noexcept;
int detail_bone(const CookedSkeletonAsset&, int b) noexcept;
void apply_detail(AnimationClip&, const CookedSkeletonAsset&, std::span<const DetailFrame>);
std::vector<DetailFrame> recover_detail(const AnimationClip&, const CookedSkeletonAsset&);
std::vector<DetailFrame> read_detail(const std::filesystem::path&);
void write_detail(const std::filesystem::path&, std::span<const DetailFrame>);
std::string encode_detail_hex(std::span<const DetailFrame>);
std::vector<DetailFrame> decode_detail_hex(std::string_view);
int contact_bits(char label) noexcept;
inline constexpr int max_layers = 32;
inline constexpr int max_frames = 18000;
inline constexpr std::array<int, 4> ends{13, 19, 24, 28};
inline constexpr const char* groups[]{"Root", "Spine", "Head", "Left arm", "Right arm", "Left leg", "Right leg"};
inline constexpr float epsilon = .00001f;
int group(int bone) noexcept;
bool supported(const CookedSkeletonAsset&) noexcept;
CookedSkeletonAsset body(const CookedSkeletonAsset&);

struct Weight {
    float time{}, value{};
};
struct Goal {
    int joint{13};
    float begin{}, end{}, fade{.1f}, weight{1};
    glm::vec3 pole{}; // model-space direction, zero follows the source bend
    bool hold_rotation{};
    glm::quat orientation{1, 0, 0, 0};
    std::vector<Vec3Key> positions;
    std::vector<QuatKey> orientations;
};
struct Layer {
    std::string name;
    bool additive{}, mute{}, solo{};
    float weight{1};
    std::vector<Weight> envelope;
    std::vector<BoneAnimationTrack> tracks;
    std::vector<Goal> goals;
    int interpolation{};  // linear, smoothstep or held
    std::string contacts; // Incoming heel/toe labels on a full-body override.
};
struct Warp {
    bool enabled{};
    float begin{}, end{}, yaw{}; // degrees relative to the authored end heading
    glm::vec3 target{};
};
struct Platform {
    glm::vec3 center{};
    glm::vec2 size{.18f, .42f}, slope{};
    float height(glm::vec3 v) const noexcept {
        return center.y + slope.x * (v.x - center.x) + slope.y * (v.z - center.z);
    }
};
struct Ground {
    float height{};
    glm::vec2 slope{};
};
struct Cleanup {
    float height{}, slope_x{}, slope_z{}, clearance{.045f}, speed{.45f}, smooth{};
    float placement{}, lock{}, balance{}, flight{}, pull{.7f};
    glm::vec2 travel{}; // virtual controller speed for in-place clips
    bool enabled{true};
    std::vector<Platform> platforms;
    int contact_mode{}; // 0 automatic, 1 recorded, 2 agreement
};
Ground ground(const Cleanup&, glm::vec3) noexcept;
struct ContactEdit {
    int foot{}, first{}, last{};
    bool planted{};
};
struct Document {
    float duration{2.f}, rate{30.f};
    bool loop{};
    std::vector<Layer> layers;
    std::vector<AnimationEventDef> events;
    Warp warp;
    Cleanup cleanup;
    std::vector<ContactEdit> contact_edits;
    std::string contacts;
    bool full{};
    int count() const noexcept;
    float time(int frame) const noexcept;
    int frame(float t) const noexcept;
    std::size_t keys() const noexcept;
    std::size_t bytes() const noexcept;
};
struct Contact {
    int foot{}, first{}, last{};
    glm::vec3 anchor{};
};
struct Sample {
    glm::vec3 root{}, center{};
    std::array<glm::vec3, 2> feet{};
    float slide{}, penetration{}, unsupported{}, gravity_error{}, target_error{};
};
struct Report {
    float slide{}, penetration{}, unsupported{}, gravity_error{}, target_error{};
    int airborne{}, planted{};
    int slide_frame{}, penetration_frame{}, unsupported_frame{}, gravity_frame{}, target_frame{};
};
struct LoopSeam {
    int joint{};
    float angle{}, height{}, velocity{};
};
struct Result {
    AnimationClip clip;
    Extension extension;
    struct Marker {
        int bit, first, last;
    };
    std::string recorded;
    std::vector<Marker> markers;
    std::vector<Contact> contacts;
    std::vector<Sample> samples;
    Report before, after;
    LoopSeam seam;
};
struct TimeEdit {
    float first{}, last{}, replacement{}, previous_length{}, length{};
    float map(float t) const noexcept;
    void apply(BoneAnimationTrack&, int interpolation = 0) const;
};
TimeEdit retime(Document&, int first, int last, int new_last);
Document unbake(const CookedSkeletonAsset&, const AnimationClip&, const Extension& = {});
void split_detail(Document&, std::span<const DetailFrame>);
bool has_detail(const Document&) noexcept;
bool has_contacts(const Document&) noexcept;
DetailFrame detail_pose(const Document&, float time);
void grip(Layer&, const CookedSkeletonAsset&, int side, float time, float close, float spread);
void validate(const Document&);
void reduce(Layer&, float position_mm, float rotation_degrees);
void set_joint(Layer&, const CookedSkeletonAsset&, int joint, float time, const BoneLocalTransform&);
BoneLocalTransform joint_value(const Layer&, const CookedSkeletonAsset&, int joint, float time);
void erase_joint(Layer&, int joint, const Document&, int frame);
void set_position(Goal&, float time, glm::vec3);
glm::vec3 position(const Goal&, float time, int interpolation = 0);
void set_orientation(Goal&, float time, glm::quat);
glm::quat orientation(const Goal&, float time, int interpolation = 0);
Layer extract_ik(const Document&, const CookedSkeletonAsset&, const AnimationClip&, int first, int last, int joint);
Layer close_loop(const Document&, const CookedSkeletonAsset&, int tail, bool preserve_turn);
LoopSeam measure_seam(const Result&);
void set_weight(Layer&, float time, float value);
float envelope(const Layer&, float time);
void compose(const Document&, const CookedSkeletonAsset&, float time, SkeletonPose&);
Result bake(const Document&, const CookedSkeletonAsset&, const AnimationClip& source,
            std::span<const TimeEdit> extra_timing = {});
void overlay_take(Document&, const CookedSkeletonAsset&, AnimationClip, int first, int last, int mask, float fade,
                  bool additive, const Extension& extra = {});
// Find a phase of the incoming take against the outgoing foot pose, velocity
// and desired trajectory. Store a normal editable override with a keyed fade.
float transition(Document&, const CookedSkeletonAsset&, const AnimationClip& outgoing, AnimationClip incoming,
                 float start, float fade, glm::vec2 velocity, float turn, int mask, const Extension& extra = {});
void write_document(const std::filesystem::path&, const Document&, const CookedSkeletonAsset&);
Document read_document(const std::filesystem::path&, const CookedSkeletonAsset&);
Document decode_document(const nlohmann::json&, const CookedSkeletonAsset&);
} // namespace nane::soma
