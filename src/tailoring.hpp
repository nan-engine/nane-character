#pragma once

#include "cooked_model_asset.hpp"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace nane {
struct CharacterPackage;
struct CharacterMeshBuildResult;
struct BakedPbrTextureSet;
struct WardrobeSlotMesh;

namespace tailoring {
using V2 = glm::vec2;
using V3 = glm::vec3;
using Id = std::uint32_t;
using Triangle = std::array<Id,3>;
using Ring = std::vector<V2>;
inline constexpr Id max_points = 24000;
inline constexpr Id max_panels = 24;
inline constexpr Id max_tile = 256;
inline constexpr std::array slots{"Upper", "Lower", "Outer", "Footwear", "Headwear", "Gloves", "Neckwear"};
inline constexpr std::array styles{"Vest", "Tunic", "Dress", "Skirt", "Cape", "Blank", "Ball gown", "Jeans", "Hooded jacket",
                                  "Shoes", "Winter boots", "Knit beanie", "Trapper hat", "Gloves", "Scarf"};
inline constexpr Id first_accessory=9;
// Dependency order for re-fitting, drape capture and playback.
inline constexpr std::array<Id,slots.size()> fitting_order{3,4,5,1,0,2,6};
inline constexpr std::array<Id,slots.size()> defaults{0,3,4,9,11,13,14};
struct Measure {const char* key; const char* label; float low,high,initial;};
using Dimensions=std::array<float,6>;
[[nodiscard]] std::span<const Measure> measures(Id style);
inline constexpr std::array fabrics{"Cotton", "Silk", "Jersey", "Denim", "Taffeta", "Wool", "Tulle",
                                    "Insulated", "Quilted", "Heavy denim"};
inline constexpr std::array weaves{"Linen", "Denim", "Jersey", "Twill", "Plaid", "Print", "Brocade", "Wool tartan"};
inline constexpr std::array names{"cloth_upper", "cloth_lower", "cloth_outer",
                                 "cloth_footwear", "cloth_headwear", "cloth_gloves", "cloth_neckwear"};
inline constexpr std::array poses{"Bind", "Sitting", "Arms up", "Step", "Squat", "Clip frame"};
inline constexpr Id clip_pose=Id(poses.size()-1);
inline constexpr std::array brushes{"Set", "Add", "Erase", "Smooth"};
inline constexpr std::array finishes{"Plain", "Jeans front", "Jeans back", "Belt", "Belt back",
                                     "Zip & welts", "Storm flap", "Ribbed cuff", "Hood facing", "Laced leather", "Rubber tread", "Rib knit", "Shearling", "Waxed hide", "Snap strap"};
[[nodiscard]] constexpr bool below(Id piece,Id edit) {
    return (edit==0 && piece==1) ||
           (edit==2 && (piece==0 || piece==1 || piece==4 || piece==5)) ||
           (edit==1 && piece==3) ||
           (edit==6 && (piece==0 || piece==2));
}

// Local pattern coordinates and world placement are Y-up, in metres. Each
// contour has implicit closure. Ring zero is the outline, the rest are holes.
struct Fabric {
    V3 color{.22f,.49f,.58f};
    float thickness = .0016f, stretch = .08f, bend = .35f, density = 190.f;
    float repeat = .12f, roughness = .81f;
    float recovery = .28f, damping = .24f;
    Id weave{};
    std::vector<std::uint8_t> print; // RGB swatch embedded once, no external file dependency.
    float weft=-1, ease{}, crease{}; // -1 links weft compliance to warp for older patterns.
    float length_ease{}; // Along-grain allowance independent of width.
    float lining{}, fill{}, softness=.72f, quilt{}; // metres, except compressibility
    V3 lining_color{.17f,.20f,.235f};
    [[nodiscard]] float mass() const noexcept {
        // Face fabric in g/m² plus a woven lining and a low-density batt.
        return density+lining*120000.f+fill*8200.f;
    }
    [[nodiscard]] bool lined() const noexcept {return lining>0 || fill>0;}
};
// Sparse cross-sections place a flat cut around a limb before the first
// solve. These are placement guides, independent of cloth mesh density.
struct Guide {
    float y{},left{},right{};
    std::array<V3,5> arc{};
};
struct Panel {
    std::string name;
    std::vector<Ring> rings;
    V3 origin{};
    float yaw{}, wrap{}; // degrees, cylindrical radius (zero for flat pieces)
    bool back{};
    Fabric fabric;
    float hoop{}; // Optional petticoat radius at the hem, in metres.
    float sector{}; // Radians of the flat annular sector, zero for a straight cut.
    Id gathers{};   // Initial folds across a half-turn. Free to move after placement.
    float binding{}; // Width at free edges, in metres.
    V3 thread{.88f,.69f,.38f};
    bool topstitch{};
    bool skirt_skin{}; // Smooth pelvis/thigh blend across a loose hem.
    std::vector<Guide> guides{};
    int leg{}; // -1/+1 in bind space, zero for non-leg panels.
    int arm{};
    Id finish{};
    int hand{}; // Project the cut onto the hand surface, +1 left or -1 right.
    bool pressed{}; // Use the draped guides as the stress-free shape of flexible cloth.
    bool curved{}; // Smooth transitions through the measured sections.
    float fringe{}; // Loose yarn at the last cross section, in metres.
    bool sole{};
    int forepart{}; // -1/+1 for the two sides of a toe quarter, also on its sole.
    [[nodiscard]] V3 place(V2 local) const;
    [[nodiscard]] float fall(V2 local) const noexcept;
};
struct Edge {
    Id panel{}, ring{}, corner{};
    auto operator<=>(const Edge&) const = default;
};
struct Seam {
    Edge a, b;
    bool reverse{};
};
struct Pin {
    Id panel{};
    V2 local{};
    V3 target{};
};
// Lengths use the same reference millimetres as the last measurements.
struct Footwear {
    Id lacing=1, pairs=10, tread=1, rows=11;
    float cord=4.4f, spread=45, reach=86, eyelet=11.5f, depth=8, gap=5, bevel=1.6f;
    bool tie=true,compact=false;
    float cuff=29,welt=4;
    V3 lace{.79f,.59f,.37f},metal{.64f,.48f,.32f},rubber{.187f,.178f,.16f};
    bool operator==(const Footwear&) const = default;
};
struct Pattern {
    Id slot{};
    bool arm_space{};
    float height = 1.78f, spacing = .022f;
    std::vector<Panel> panels;
    std::vector<Seam> seams;
    std::vector<Pin> pins;
    bool formed{}; // Retain the shaped last instead of relaxing it as loose cloth.
    Dimensions dimensions{};
    Footwear footwear{};
    std::optional<Id> block; // Source of the unedited measurement contours.
};
struct Point {
    V2 local{};
    Id panel{}, weld{};
};
struct Sheet {
    std::vector<Point> points;
    std::vector<Triangle> faces;
    std::vector<V3> positions;
    std::vector<float> loft; // Settled filling depth at each point. Empty for a single textile.
    std::vector<float> gauge; // Textile and lining under pressure, in metres.
};
struct Body;
class Collider;
// An intermediate key can adjust the direction of the bonded material
// at selected welds without changing its thickness.
struct FoldTurn {Id point; V3 outward;};
// One sewn surface carries tangential stretch. The bonded sandwich adds a
// compressible normal degree of freedom at each weld, shared by all UV copies.
class ClothShell {
public:
    void build(const Pattern&,const Sheet&);
    void reset_fill(Sheet&) const;
    void limit(Id point,float space) noexcept;
    void compress(Sheet&,std::span<const float> pressure);
    // True when the exterior and rims cleared the collider without adjustment.
    bool confine(Sheet&,const Body&,const Collider&);
    void update(const Sheet&);
    void turn(const Sheet&,std::span<const FoldTurn>);
    void occlusion(const Sheet&,std::span<V2> output) const;
    void settle(Sheet&,std::span<const float> strain);
    void bend_edges(Sheet&,std::span<const float> inverse_mass) const;
    [[nodiscard]] bool ease_folds(Sheet&,float spacing,float margin=0.f);
    [[nodiscard]] bool padded() const noexcept {return padded_;}
    [[nodiscard]] float depth(Id point) const noexcept {return base_[point]+rest_[point];}
    [[nodiscard]] float fitted_depth(const Sheet& sheet,Id point) const noexcept {
        const auto j=sheet.points[point].weld;
        return (sheet.gauge.empty()?base_[j]:sheet.gauge[j])+(sheet.loft.empty()?rest_[j]:sheet.loft[j]);
    }
    [[nodiscard]] float displayed_depth(Id point) const noexcept;
    // Exterior first, lining second, followed by hard-normal edge strips.
    std::vector<V3> positions,normals;
    std::vector<Triangle> faces;
    std::vector<Id> source;
private:
    std::vector<float> base_,rest_,softness_,space_,curvature_;
    std::vector<V3> direction_;
    std::vector<std::array<Id,2>> borders_;
    struct HemBend {Id a,b,c; float turn,stiffness;};
    std::vector<HemBend> hems_;
    bool padded_{};
    void directions(const Sheet&);
    void project(const Sheet&);
    bool confine_faces(Sheet&,const Body&,const Collider&);
};
[[nodiscard]] float quilt_profile(const Fabric&,V2 local) noexcept;
inline constexpr Id max_drapes=16;
struct DrapeSample {
    std::string label;
    std::vector<glm::mat4> motion;
    struct Point {V3 position; float gauge,loft;};
    std::vector<Point> points;
    std::vector<FoldTurn> turns;
    float time_seconds{-1.f}; // Exact sample time for clip baking, independent of the pose driver.
};
// Undo states and the editable outfit share immutable captures. Only the
// editor or offline baker reads these arrays, never an animation frame.
using Drapes=std::vector<std::shared_ptr<const DrapeSample>>;
struct Garment {
    Pattern pattern;
    Sheet sheet;
    std::vector<CookedSkinVertex> skin;
    bool hand_weights{};
    Drapes drapes{};
};
using Outfit = std::vector<Garment>;
using Skin = std::vector<CookedSkinVertex>;
enum class TrimSurface { cord, brass, tongue, facing, rubber, cuff, welt, count, fringe };
inline constexpr float shoe_strip=.125f;
struct GarmentDetails {
    struct Vertex {
        V3 p,n,t;
        V2 uv;
        Id source;
        CookedSkinVertex skin;
        TrimSurface surface;
        float sign;
    };
    std::vector<Vertex> vertices;
    std::vector<Triangle> faces;
};
[[nodiscard]] V3 deform(V3,const CookedSkinVertex&,std::span<const glm::mat4>,float w=1);
[[nodiscard]] bool has_details(const Pattern&);
[[nodiscard]] bool has_footwear(const Pattern&);
[[nodiscard]] GarmentDetails garment_details(const Pattern&,const Sheet&,const ClothShell&,const Skin&);
[[nodiscard]] nlohmann::json footwear_json(const Footwear&);
[[nodiscard]] Footwear read_footwear(const nlohmann::json&);

using PoseMix=std::array<float,max_drapes>;
struct ShapeDelta { V3 position{},normal{},remainder{}; };
[[nodiscard]] PoseMix drape_mix(const Drapes&,const CookedSkeletonAsset&,std::span<const glm::mat4>);
void save_drape(Drapes&,const CookedSkeletonAsset&,const Sheet&,std::span<const glm::mat4>,const std::string&,float time_seconds=-1.f,
                std::span<const FoldTurn> turns={});
[[nodiscard]] std::vector<ShapeDelta> drape_delta(const Garment&,const ClothShell& bind,const DrapeSample&);
void apply_drapes(ClothShell&,const Garment&,const PoseMix&);

[[nodiscard]] float influence(const CookedSkinVertex&,Id joint) noexcept;
[[nodiscard]] CookedSkinVertex interpolate_skin(const Skin&,Triangle,V3 bary);
// A brush moves on the sewn surface, including across UV splits. Close
// folds, opposite legs and the two sides of a slit remain independent.
class WeightBrush {
public:
    void build(const Sheet&);
    void apply(const Sheet&,Skin&,const CookedSkeletonAsset&,Id point,Id joint,Id mode,float radius,float strength,float target);
private:
    struct EdgeLength { float length; Id end; };
    std::vector<std::vector<EdgeLength>> links_;
    std::vector<float> distance_;
    std::vector<EdgeLength> heap_;
    Skin previous_;
};

struct Body {
    struct Vertex { V3 p, normal; CookedSkinVertex skin; V3 color{.56f,.58f,.60f}; };
    std::vector<Vertex> vertices;
    std::vector<Triangle> faces;
    float height{}, shoulders{}, hips{}, half_shoulder{}, left_sign=1;
    Id bones{};
    bool soma{};
    CookedSkeletonAsset rig;
    [[nodiscard]] V3 joint(Id bone) const;
};
[[nodiscard]] Body mannequin(const CharacterPackage& pkg);
[[nodiscard]] Body mannequin(const CookedModelAsset& model);
[[nodiscard]] float arm_clearance(const Outfit&, const CookedSkeletonAsset&, float height);
[[nodiscard]] Pattern draft(const Body& body, Id style);
[[nodiscard]] Pattern accessory(const Body&,Id style,const Dimensions&);
[[nodiscard]] Pattern resize_accessory(const Pattern&,const Body&,const Dimensions&);
[[nodiscard]] Pattern jeans(const Body&);
[[nodiscard]] Pattern jacket(const Body&);
void set_fabric(Fabric&,Id preset);
void flare(Panel&,float ratio);
void resize(Pattern&, float height);
void validate(const Pattern&);
[[nodiscard]] Sheet cut(const Pattern&,const Body* body=nullptr);
[[nodiscard]] std::array<V2,2> ends(const Pattern&, Edge);
void unpick(Pattern&, Edge);
void sew(Pattern&, Edge, Edge, bool reverse);
void insert_corner(Pattern&, Edge, V2);
void remove_corner(Pattern&, Edge);
void remove_ring(Pattern&, Edge);
void slash(Pattern&, Edge, V2 start, V2 tip, float opening);
[[nodiscard]] nlohmann::json pattern_json(const Pattern&);
[[nodiscard]] Pattern read_pattern(const nlohmann::json&);
[[nodiscard]] nlohmann::json outfit_json(const Outfit&);
[[nodiscard]] Outfit read_outfit(const nlohmann::json&, Id bone_count);
[[nodiscard]] nlohmann::json read_file(const std::filesystem::path&);
[[nodiscard]] nlohmann::json portable_pattern(const Pattern&,const Body&);
[[nodiscard]] Pattern fit_pattern(const nlohmann::json&,const Body&,bool grade=true);
void save_pattern(const std::filesystem::path&,const Pattern&,const Body&);
[[nodiscard]] const Garment* find(const Outfit&, Id slot) noexcept;
void replace(Outfit&, Garment);
void import_print(Fabric&, const std::filesystem::path&);

struct Closest {
    float distance2{};
    Id face{};
    V3 p{}, n{}, bary{};
};
class Collider {
public:
    void build(const Body&);
    void refit(const Body&);
    [[nodiscard]] Closest nearest(const Body&, V3 p) const;
    [[nodiscard]] Closest facing(const Body&,V3 p,V3 normal,float reach) const;
    [[nodiscard]] bool intersects(const Body&,const std::array<V3,3>&) const;
    struct ArmContacts { Id arm{},hand{}; };
    [[nodiscard]] ArmContacts arm_contacts(const Body&) const;
    [[nodiscard]] std::optional<Closest> crossing(const Body&,const std::array<V3,3>&,
                                                  std::span<const std::uint8_t> skip={}) const;
    [[nodiscard]] float room(const Body&,V3 origin,V3 direction,float distance) const;
private:
    struct Node { V3 lo, hi; Id first, count, right; };
    std::vector<Node> nodes_;
    std::vector<Id> order_;
    Id split(const Body&, Id first, Id count);
    void query(const Body&, V3 p, Id node, Closest& best) const;
};

struct StrainPeak {
    Id link{},a{},b{},panel{};
    float rest{},length{},ratio{};
    bool seam{};
};
struct FitReport {
    Id vertices{},centres{},deepest{};
    Id underlayers{},under_vertices{},under_centres{};
    float under_depth_mm{};
    float depth_mm{},p95_strain{};
    std::optional<float> seat_gap_mm;
    Id crossings{},body_faces{},support_faces{},hand_crossings{},arm_crossings{};
    Id shell_crossings{},shell_body_faces{},shell_support_faces{};
    // Upper triangle: outside/outside, outside/lining, outside/rim,
    // lining/lining, lining/rim, rim/rim. The two faces of one fold count once.
    std::array<Id,6> shell_pairs{};
    std::array<Id,3> body_by_surface{},support_by_surface{};
    StrainPeak peak{};
    std::vector<Id> markers,folds,intersections;
};
enum class WeightLimit { single, residual, body, support, fold, strain, uncertified, count };
struct WeightReport {
    Id points{},single{},near_rigid{},expanded{},changed{},rejected{},limited{},poses{},examples{};
    std::array<Id,std::size_t(WeightLimit::count)> reasons{};
};
struct PanelError {
    Id points{},changed{};
    float before_mm{},after_mm{},worst_mm{};
};
struct LearnReport {
    WeightReport weights;
    FitReport before,cloth,after;
    std::vector<PanelError> panels;
};
using Surface=std::array<V3,3>;
[[nodiscard]] bool crosses_face(const Surface&,const Surface&);

class ClothContact {
public:
    enum class Phase { drape,thickness,check };
    void build(const Sheet&,const ClothShell&);
    [[nodiscard]] bool resolve(Sheet&,std::span<const float> clearance,float spacing,ClothShell&,bool first,
                               Phase phase=Phase::drape);
    [[nodiscard]] bool moved(Id root) const noexcept {return weights_[root]>0;}
    [[nodiscard]] bool shell_clear() const noexcept {return clear_;}
private:
    struct Box {V3 lo,hi;};
    struct Node {Box box; Id first,count,right; bool dirty{};};
    std::vector<Node> nodes_;
    std::vector<Id> order_;
    std::vector<Box> bounds_;
    bool clear_{};
    std::vector<Triangle> roots_;
    std::vector<Triangle> rims_;
    std::vector<V3> offsets_;
    std::vector<float> weights_;
    Id split(const Sheet&,Id first,Id count);
};
class Simulation {
public:
    // One body BVH per fitting session. Pattern edits only rebuild the sheet.
    void set_body(Body);
    void reset(const Pattern&, const Garment* resume = nullptr);
    [[nodiscard]] Skin recut(const Pattern&,const Pattern& old_cut,const Sheet& old,const Skin& prior,bool keep_fit);
    void layers(const Outfit&,Id active_slot,std::span<const glm::mat4> matrices={},bool corrected=false);
    void update_layer(const Simulation&,Id first);
    void pose(const Body& bind,const Garment&,const Outfit&,Id test,float blend,bool physical,Pattern& active,
              std::span<const glm::mat4> clip={},float spread=0,bool corrected=false);
    void step(const Pattern&);
    void refold(float margin,bool project_only);
    [[nodiscard]] std::vector<FoldTurn> guide_folds(const Garment&);
    void grab(Id point, V3 target, float radius);
    void release() noexcept { drag_.clear(); }
    void pins(const Pattern&);
    [[nodiscard]] Garment bake(const Pattern&) const;
    [[nodiscard]] FitReport inspect() const;
    [[nodiscard]] Skin learn(const Simulation& fitting,const Skin& original,float strength,
                             WeightReport* report=nullptr,const Drapes& examples={}) const;
    [[nodiscard]] const Sheet& sheet() const noexcept { return sheet_; }
    [[nodiscard]] const ClothShell& shell() const noexcept {return shell_;}
    [[nodiscard]] const Body& body() const noexcept { return body_; }
    [[nodiscard]] const Body& support() const noexcept { return support_; }
    [[nodiscard]] std::span<const glm::mat4> motion() const noexcept {return motion_;}
    [[nodiscard]] std::span<const float> strain() const noexcept { return strain_; }
    [[nodiscard]] std::span<const Id> pinned() const noexcept { return pinned_; }
    [[nodiscard]] float speed() const noexcept { return speed_; }
    [[nodiscard]] Id steps() const noexcept { return steps_; }
    float gravity = 1.f;
    bool self_contact = true;
private:
    friend struct PlaybackCheck;
    struct Link { Id a, b; float rest, compliance, lambda; V3 grain{}; float allowance{}; };
    struct Patch { Triangle face; V3 normal; float area; };
    struct Hinge { Id a,b,c,d; float strength, length, rebound,retention,memory{}; };
    struct Handle { Id id; V3 target; float weight; };
    struct Contact { V3 point{}, normal{}; float margin{}; bool rigid{}; float relief{}; };
    Body body_;
    Collider collider_;
    Body support_;
    Id layer_points_{},layer_faces_{},layer_count_{};
    Collider support_collider_;
    std::vector<Contact> outer_contacts_;
    std::vector<float> trim_relief_; // Per support face, empty for plain cloth.
    std::vector<V3> follow_;
    std::vector<glm::mat4> motion_;
    V3 seat_{}, half_seat_{};
    void support_contact(bool refresh);
    Sheet sheet_;
    ClothShell shell_;
    ClothContact contact_;
    std::vector<Link> links_;
    struct RestFrame { V2 weft{},warp{}; float area{}; };
    std::vector<RestFrame> rest_frames_;
    std::vector<Patch> patches_;
    std::vector<Hinge> folds_;
    std::vector<V3> previous_, sum_, outward_;
    std::vector<V2> previous_depth_;
    std::vector<std::uint8_t> blocked_;
    bool separated_{};
    void preserve_contacts(bool exterior_clear);
    struct Gap {Id point; V3 normal,origin; float distance;};
    std::vector<Gap> gaps_;
    void find_gaps(const Pattern&,std::span<const V3> guides);
    void order_surfaces();
    std::vector<V3> rest_positions_,rest_normals_;
    void closing_folds(std::span<const V3> rest,std::span<const V3> facing);
    bool separate_folds();
    std::vector<Id> counts_, pinned_;
    std::vector<float> mass_inv_, strain_, clearance_;
    std::vector<float> drop_,freedom_;
    struct Buckle {
        glm::vec4 phase{},load{};
        float weight{};
        float amplitude{},retention{},curvature{},pressure{};
    };
    std::vector<Buckle> buckles_;
    std::vector<Handle> drag_, fixed_;
    struct Tether { V3 origin; float limit; };
    std::vector<Tether> tethers_;
    std::vector<Contact> contacts_;
    std::vector<int> cells_, next_;
    Id steps_{};
    float speed_{}, spacing_{};
    void initialise(const Pattern&,Sheet,bool resume);
    void close_seams();
    void straighten();
    void limit_stretch(int iterations,float slack,bool slide=false);
    void unfold();
    void buckle();
    void separate();
    void collide(bool refresh,bool local=false);
    void contact_faces(bool local=false);
    void clear_edges();
    void resolve_creases(bool local=false);
    void measure_strain();
};
[[nodiscard]] WardrobeSlotMesh mesh(const Garment&, float height);
void occlude(const Outfit&,float height,std::span<const V3> positions,std::span<std::uint8_t> covered);
[[nodiscard]] BakedPbrTextureSet textures(const Garment&, Id resolution);
[[nodiscard]] std::vector<std::uint8_t> preview_atlas(const Pattern&, const Sheet&, Id resolution, std::vector<V2>& uv,
                                                      std::span<V2> lining_uv={});
[[nodiscard]] V3 swatch(const Fabric&, V2 local);
[[nodiscard]] Outfit load_gnm_outfit(const std::filesystem::path& model, Id bone_count);
[[nodiscard]] Body fitting_body(const std::filesystem::path& model,CookedModelAsset&);
// Stage an editable GNM revision in a new private folder. No project writes.
struct ExportOptions {bool full_body{},pose_clips{};};
void include_clip(const std::filesystem::path& staged,const AnimationClip&);
void retain_clips(const std::filesystem::path& source,const std::filesystem::path& staged);
[[nodiscard]] ExportOptions export_options(const std::filesystem::path&);
void stage_gnm(const std::filesystem::path& model, const std::filesystem::path& folder, const Outfit&,ExportOptions);
} // namespace tailoring
} // namespace nane
