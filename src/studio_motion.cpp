#include "character_studio_shell.hpp"
#include "character_gnm_head.hpp"
#include "hair_bake.hpp"
#include "imported_publication.hpp"
#include "binary_store.hpp"
#include "scene_uuid.hpp"
#include "studio_widgets.hpp"
#include <algorithm>
#include <bit>
#include <type_traits>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <dxgi.h>
#include <wrl/client.h>

namespace nane {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Path = fs::path;
std::string utf8(const Path& p) {
    auto text = p.generic_u8string();
    return {text.begin(), text.end()};
}
Path path(std::string_view s) {
    return Path(std::u8string(s.begin(), s.end()));
}
template<std::size_t N>
void assign(std::array<char, N>& out, std::string_view text) {
    const auto size = std::min(N - 1, text.size());
    std::copy_n(text.begin(), size, out.begin());
    out[size] = 0;
}
std::string lower(std::string s) {
    for (auto& ch : s) if (ch >= 'A' && ch <= 'Z') ch = char(ch + 'a' - 'A');
    return s;
}
Json read(const Path& p) {
    std::error_code ec;
    if (fs::file_size(p, ec) > 4 * 1024 * 1024 || ec) return Json::object();
    std::ifstream stream(p, std::ios::binary);
    auto j = Json::parse(stream, nullptr, false);
    return j.is_object() || j.is_array() ? j : Json::object();
}
void write(const Path& p, const Json& j) {
    std::ofstream f(p, std::ios::binary);
    f << j.dump(2);
    f.close();
    if (!f) throw std::runtime_error("Cannot write " + utf8(p));
}
std::string field(const Json& j, const char* key, std::string fallback = {}) {
    auto i = j.find(key);
    return i != j.end() && i->is_string() ? i->get<std::string>() : fallback;
}
Path environment(const wchar_t* key) {
    std::wstring buffer(32768,L'\0');
    const DWORD length = GetEnvironmentVariableW(key,buffer.data(),DWORD(buffer.size()));
    if (!length || length>=buffer.size()) return {};
    buffer.resize(length);
    return Path(buffer);
}
Path local() {
    return environment(L"LOCALAPPDATA") / L"Kimodo";
}
Path home() {
    const auto value = environment(L"KIMODO_HOME");
    return !value.empty() ? value : local() / "75ed52d2";
}
bool file(const Path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}
Path profile_directory() {
    // Packaged and standalone processes can see different LocalAppData folders.
    // A profile outside AppData lets both launchers use the same model files.
    const auto user = environment(L"USERPROFILE");
    return user.empty() ? Path{} : user / ".nane/CharacterStudio";
}
Path capture_home() {
    const auto override_path=environment(L"NANE_GEMX_HOME");
    return (override_path.empty() ? profile_directory()/"gem-x" : override_path)/"v1";
}
Path preferences() {
    const auto shared = profile_directory();
    if (!shared.empty() && file(shared / "kimodo.json")) return shared / "kimodo.json";
    return local().parent_path() / "nane/CharacterStudio/kimodo.json";
}
Path cpp_weights() {
    const auto shared = profile_directory();
    std::error_code ec;
    if (environment(L"KIMODO_HOME").empty() && !shared.empty() && fs::is_directory(shared / "weights",ec))
        return shared / "weights";
    return home() / "weights";
}
bool inside(const Path& root, const Path& p) {
    std::error_code ec;
    const auto dir = fs::weakly_canonical(root, ec);
    if (ec) return false;
    const auto resolved = fs::weakly_canonical(p, ec);
    if (ec) return false;
    const auto rel = resolved.lexically_relative(dir);
    return !rel.empty() && !rel.is_absolute() && *rel.begin() != "..";
}
Path pick(SDL_Window* window, const wchar_t* filter, const Path& start) {
    std::wstring buffer(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
        SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    dialog.lpstrFilter = filter;
    dialog.lpstrInitialDir = start.c_str();
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&dialog) ? Path(buffer.c_str()) : Path{};
}
void open_external(const Path& exe, const Path& document = {}) {
    const auto args = L"\"" + document.wstring() + L"\"";
    const auto result = ShellExecuteW(nullptr, L"open", exe.c_str(), document.empty() ? nullptr : args.c_str(),
                                     nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) throw std::runtime_error("Cannot open " + utf8(exe));
}
bool humanoid(const Path& skin) {
    std::ifstream f(skin, std::ios::binary);
    std::array<char, 32> header{};
    if (!f.read(header.data(), header.size()) || std::string_view(header.data(),7) != "VCRSKIN") return false;
    std::uint32_t count{};
    std::memcpy(&count, header.data()+12, sizeof count);
    if (!count || count > max_skeleton_bones) return false;
    bool body = false, head = false;
    for (std::uint32_t i=0; i<count; ++i) {
        std::uint32_t size{};
        if (!f.read(reinterpret_cast<char*>(&size),4) || size > 1024) return false;
        std::string name(size, '\0');
        if (!f.read(name.data(), size) || !f.seekg(108, std::ios::cur)) return false;
        name = lower(name);
        body |= name.contains("hips") || name.contains("pelvis") || name.contains("spine") || name.contains("neck");
        head |= name.contains("head") || name.contains("jaw") || name.starts_with("morph:");
        if (body && head) return true;
    }
    return false;
}
std::string take_slug(const std::string& name) {
    auto slug = sanitize_character_slug(name);
    if (slug.empty()) slug = "take";
    // Preserve Cyrillic take names instead of collapsing every name to "character".
    if (std::ranges::any_of(name,[](unsigned char ch){ return ch>=128; })) {
        std::wstring text;
        const auto wide=path(name).wstring();
        for (wchar_t ch : wide) {
            if (text.size()>=48 && !(ch>=0xdc00 && ch<=0xdfff)) break;
            if ((ch>=0x80 && ch!=0x202e) || (ch>=L'0' && ch<=L'9') ||
                (ch>=L'A' && ch<=L'Z') || (ch>=L'a' && ch<=L'z')) text+=ch;
            else if (!text.empty() && text.back()!=L'_') text+=L'_';
        }
        if (!text.empty()) slug=utf8(Path(text));
    }
    return slug;
}
Path unique_folder(const Path& root, const Path& base, const std::string& name,
                   const DevCharacters* store=nullptr) {
    if (!inside(root, base)) throw std::runtime_error("Choose a character inside the project.");
    fs::create_directories(base);
    const auto slug = take_slug(name);
    for (int i=1; i<=9999; ++i) {
        const auto folder = base / path(i == 1 ? slug : slug + "_" + std::to_string(i));
        if (store && store->taken(folder)) continue;
        if (fs::create_directory(folder)) return folder;
    }
    throw std::runtime_error("Choose a different name.");
}
Json take_metadata(const AssetVfs& view, const Path& key, std::uint64_t limit = 4ULL << 20) {
    const auto name = utf8(key);
    const auto* entry = view.lookup(name);
    if (!entry || entry->kind != "meta") throw std::runtime_error("Missing motion document: " + name);
    return Json::from_msgpack(view.read_all(*entry,limit));
}

// Membership belongs to this character. Prefer the VFS list once edited,
// including an empty list, so a legacy file cannot resurrect old removals.
auto removed_clips(const Path& project, const Path& folder, const std::shared_ptr<AssetVfs>& view) {
    std::set<std::string, std::less<>> names;
    const auto key = folder.lexically_relative(project)/"removed_clips.studio.json";
    Json data;
    if (view && view->lookup(utf8(key))) {
        data = take_metadata(*view,key);
    } else {
        const auto index = folder/"removed_clips.json";
        if (!fs::exists(index)) return names;
        if (!inside(folder,index)) throw std::runtime_error("Invalid removed clips path.");
        data = read(index);
    }
    if (!data.is_array() || !std::ranges::all_of(data, [](const Json& item){return item.is_string();}))
        throw std::runtime_error("Cannot read the removed clips list.");
    for (const auto& name : data) names.insert(name.get<std::string>());
    return names;
}

StudioMotion::Take stored_take(const Path& folder, Json settings) {
    const auto label = "Saved / " + utf8(folder.filename());
    return {label, {{"action","file"},{"name",label},{"settings",std::move(settings)}}, utf8(folder/"take.naneanim")};
}

void list_stored_takes(const AssetVfs& view, const Path& library, std::vector<StudioMotion::Take>& takes,
                       std::string& error) {
    const auto prefix = utf8(library) + "/";
    const auto& assets = view.index().assets;
    for (auto it=assets.lower_bound(prefix); it!=assets.end() && it->first.starts_with(prefix); ++it) {
        if (!it->first.ends_with("/take.naneanim")) continue;
        const auto folder = path(it->first).parent_path();
        if (folder.parent_path()!=library) continue;
        try {
            auto settings = take_metadata(view,folder/"settings.studio.json");
            if (!settings.is_object()) throw std::runtime_error("Invalid take settings.");
            takes.push_back(stored_take(folder,std::move(settings)));
        } catch (const std::exception& e) {
            error = it->first + ": " + e.what();
        }
    }
}

// The animation and face readers resolve paths through a mounted snapshot.
// Keep the authoring view alive for the read without replacing the renderer's
// mount or hiding the editable model in the Studio workspace.
struct TakeReader {
    std::shared_ptr<AssetVfs> view;
    Path source, folder;
    TakeReader() = default;
    TakeReader(const DevCharacters& dev, const StudioMotion::Take& take) {
        if (take.store_key.empty()) {
            source = path(field(take.job,"source"));
            return;
        }
        view = binary_view(dev.project/"assets");
        if (!view || !dev.workspace) throw std::runtime_error("The motion library store is unavailable.");
        const auto mount = dev.workspace->root/"motion/assets";
        publish_assets(mount,view);
        const auto key = path(take.store_key);
        source = mount/key;
        folder = key.parent_path();
    }
};

soma::Extension take_extension(const Json& settings, const TakeReader& take, const AnimationClip& clip,
                               const CookedSkeletonAsset& rig) {
    if (!soma::supported(rig)) return {};
    soma::Extension data;
    data.contacts=field(settings,"soma_contacts");
    const auto frames=1+std::round(clip.duration_seconds*clip.ticks_per_second);
    if (!data.contacts.empty() && (data.contacts.size()>soma::max_frames ||
        float(data.contacts.size())!=frames ||
        !std::ranges::all_of(data.contacts,[](char v){return soma::contact_bits(v)>=0;})))
        throw std::runtime_error("Invalid SOMA contact data.");
    if (!take.source.empty() && settings.is_object() && settings.value("soma77",false)) {
        if (take.view) {
            const auto detail = take_metadata(*take.view,take.folder/"soma77.studio.json",32ULL<<20);
            data.rotations=soma::decode_detail_hex(detail.at("xyzw_f32le_hex").get_ref<const std::string&>());
        } else {
            const auto base=take.source.parent_path();
            if (!inside(base,base/"soma77.f32")) throw std::runtime_error("Invalid SOMA-77 take folder.");
            data.rotations=soma::read_detail(base/"soma77.f32");
        }
        if (float(data.rotations.size())!=frames) throw std::runtime_error("SOMA-77 take lengths disagree.");
    } else data.rotations=soma::recover_detail(clip,rig);
    return data;
}
struct HandleDeleter {
    void operator()(HANDLE h) const noexcept { if (h) CloseHandle(h); }
};
using Handle = std::unique_ptr<void, HandleDeleter>;
constexpr const char* versions[]{"v1.1","v1","v1.2"};

// DXGI and CUDA do not guarantee the same device ordering on multi-GPU systems.
// Resolve the optional driver at runtime so machines without CUDA can use GGUF.
int cuda_device(std::string& label, std::size_t minimum=17ULL*1024*1024*1024) {
    std::unique_ptr<std::remove_pointer_t<HMODULE>,decltype(&FreeLibrary)> driver(
        LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),FreeLibrary);
    if (!driver) return -1;
    const auto api = [&]<class F>(const char* name, F) { return std::bit_cast<F>(GetProcAddress(driver.get(),name)); };
    using Init = int(WINAPI*)(unsigned);
    using Count = int(WINAPI*)(int*);
    using Get = int(WINAPI*)(int*,int);
    using Memory = int(WINAPI*)(std::size_t*,int);
    using Name = int(WINAPI*)(char*,int,int);
    using Capability = int(WINAPI*)(int*,int*,int);
    const auto init=api("cuInit",Init{});
    const auto count=api("cuDeviceGetCount",Count{});
    const auto get=api("cuDeviceGet",Get{});
    const auto memory=api("cuDeviceTotalMem_v2",Memory{});
    const auto name=api("cuDeviceGetName",Name{});
    const auto capability=api("cuDeviceComputeCapability",Capability{});
    int n{};
    if (!init || !count || !get || !memory || !name || !capability || init(0) || count(&n)) return -1;
    std::size_t best{};
    int selected=-1;
    for (int i=0;i<n;++i) {
        int id{},major{},minor{};
        std::size_t bytes{};
        char description[256]{};
        if (get(&id,i) || memory(&bytes,id) || name(description,sizeof description,id) ||
            capability(&major,&minor,id) || major*10+minor<75 || bytes<minimum || bytes<=best) continue;
        best=bytes;
        selected=i;
        label=std::string(description)+" / "+std::to_string(bytes>>20)+" MiB / CUDA";
    }
    return selected;
}
}

struct StudioMotion::Process {
    Handle job, child;
    Json request;
    Path character;
    bool generation{}, head{}, capture{};
    std::chrono::steady_clock::time_point started{};
    std::chrono::steady_clock::time_point next_poll{};
    double elapsed_seconds() const noexcept {
        return std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    }
    ~Process() {
        job.reset();
        if (child) WaitForSingleObject(child.get(), INFINITE);
    }
    void run(const Path& dir) {
        const auto root = executable_directory().value() / "character_studio/motion";
        const auto exe = root / "python/python.exe";
        auto command = L"\"" + exe.wstring() + L"\" -I -B -X utf8 \"" + (root / "studio.py").wstring() + L"\"";
        job.reset(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        // A user-launched Cascadeur session must outlive this short-lived worker.
        if (field(request,"action")=="open_scene")
            limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits))
            throw std::runtime_error("Cannot isolate the animation process.");
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &startup, &pi))
            throw std::runtime_error("Missing Studio runtime or failed to start " + utf8(exe));
        child.reset(pi.hProcess);
        Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job.get(), child.get()) || ResumeThread(thread.get()) == DWORD(-1)) {
            TerminateProcess(child.get(), 1);
            throw std::runtime_error("Failed to start animation worker.");
        }
    }
};

StudioMotion::StudioMotion() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        SIZE_T best{};
        bool nvidia{};
        for (UINT i=0;; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            nvidia |= desc.VendorId == 0x10de;
            if (capture_dml < 0 || desc.DedicatedVideoMemory > best) {
                best = desc.DedicatedVideoMemory;
                device = utf8(Path(desc.Description)) + " / " + std::to_string(best >> 20) + " MiB";
                capture_dml = static_cast<int>(i);
                capture_dxgi_label = device;
            }
        }
        if (nvidia) {
            gpu = cuda_device(device);
            capture_cuda = cuda_device(capture_cuda_label,0);
        }
    }
    check_capture_models();
    config = read(preferences());
    if (!config.is_object()) config = Json::object();
    enabled = !config.contains("enabled") || config["enabled"] != false;
    backend = config["backend"] == "cpp" ? 1 : config["backend"] == "nvidia" ? 2 : 0;
    model = config["model"] == "seed" ? 1 : 0;
    version = config["version"] == "v1" ? 1 : config["version"] == "v1.2" ? 2 : 0;
    detect();
    check_face_models();
}
StudioMotion::~StudioMotion() = default;
void StudioMotion::stop() noexcept {
    process.reset();
    identity_edit = applied_identity;
    body_edit = body;
}

void StudioMotion::check_face_models() {
    auto folder = environment(L"NANE_FACE_HOME");
    if (folder.empty()) folder = profile_directory() / "face-v4";
    const auto present = [&](const char* name, std::uintmax_t bytes) {
        std::error_code ec;
        return fs::file_size(folder/name, ec) == bytes && !ec;
    };
    // Fast inventory only. The isolated worker authenticates each file before inference.
    gnm_ready = present("gnm_head.npz",53838789) && present("gnm_openxr_head.npz",33613623);
    body_ready = gnm_ready && present("gnm_body.npz",78725750);
    glr_ready = present("glr.tflite",33359088) && present("glr.json",74506) && present("yunet.onnx",232589);
    gmr_ready = present("gmr.tflite",1872660656) && present("gmr.json",1615);
}

bool StudioMotion::face_supported(const CharacterStudioShell& s) const {
    return !s.imported_ || s.active_skeleton().find_bone_index("morph:jaw_drop") >= 0;
}

void StudioMotion::include_face_take(CharacterStudioShell& s, const Path& take, bool include) {
    auto& list = s.package_.face_takes;
    if (include) {
        if (list.size() >= 64) { last_error = "Choose up to 64 facial takes for export."; return; }
        if (std::ranges::find(list,take) == list.end()) list.push_back(take);
    } else std::erase(list,take);
    s.mark_package_dirty();
}

bool StudioMotion::studio_head(const Path& head) {
    if (head.filename() != "head.naneasset.json") return false;
    const auto doc = read(head);
    return field(doc, "mesh") == "head.nanemesh" && field(doc, "morphs") == "head.nanemorph" &&
        field(doc, "attribution").starts_with("Google GNM v4.0 Head and OpenXR Head");
}

void StudioMotion::sync_identity(const Path& head) {
    if (head == identity_head) return;
    identity_head = head;
    editable_identity = has_portrait || head.empty() || studio_head(head);
    applied_identity = {};
    if (!head.empty() && editable_identity) {
        const auto recipe = has_portrait ? read(head).value("gnm_portrait",Json::object()) :
            read(head.parent_path() / "gnm_identity.json");
        if (has_portrait && field(recipe,"schema")!="nane.gnm.identity.v1") editable_identity=false;
        if (field(recipe, "schema") == "nane.gnm.identity.v1") {
            try {
                const auto& values = recipe.at("adjustments");
                if (!values.is_array() || values.size() != applied_identity.adjustments.size())
                    throw std::runtime_error("Invalid GNM adjustments.");
                applied_identity = {recipe.at("seed").get<int>(), recipe.at("blend").get<float>(),
                                    values.get<decltype(applied_identity.adjustments)>()};
                if (applied_identity.seed < 0 || !(applied_identity.blend >= 0 && applied_identity.blend <= 1) ||
                    std::ranges::any_of(applied_identity.adjustments, [](float v){ return !(v >= -3.f && v <= 3.f); }))
                    throw std::runtime_error("Invalid GNM settings.");
            } catch (const std::exception&) {
                applied_identity = {};
                editable_identity = false;
                last_error = "Cannot read the GNM identity settings.";
            }
        }
    }
    identity_edit = applied_identity;
}

void StudioMotion::install_head(CharacterStudioShell& s, const Path& portrait, bool editing) {
    auto previous = s.package_;
    const auto time = s.preview_time_;
    const bool paused = s.preview_paused_;
    s.package_.gnm_head = portrait / "head.naneasset.json";
    s.package_.gnm_two_view = false;
    if (!editing) s.package_.morph_controls.clear();
    try {
        s.rebuild_preview_assets();
        if (!s.preview_error_.empty()) throw std::runtime_error(s.preview_error_);
    } catch (...) {
        s.package_ = std::move(previous);
        throw;
    }
    s.mark_package_dirty();
    if (editing) {
        s.set_preview_time(time);
        s.preview_paused_ = paused;
        if (previous.gnm_head.empty()) s.focus_camera_face();
    } else {
        s.focus_camera_face();
        s.set_preview_clip("idle");
        s.preview_facial_ = {};
        current.clear();
        sync_selection(s);
    }
    page = StudioPanel::face;
}

bool StudioMotion::publish_head(CharacterStudioShell& s, std::string& error) {
    // Keep intermediate variations out of the project. Save and Cook materialize
    // just the visible portrait, in a new directory separate from its source.
    if (s.gnm_edit_dir_.dir.empty()) return true;
    const auto portrait = s.gnm_edit_dir_.dir / "portrait";
    if (s.package_.gnm_head != portrait / "head.naneasset.json") return true;
    Path out;
    std::vector<Path> created;
    try {
        out = unique_folder(s.project_directory_,
            s.project_directory_/"characters/heads"/s.character_path_.stem().stem(), "gnm");
        if (dev.workspace) {
            const auto license=portrait/"GOOGLE_GNM.txt";
            if (!file(license)) fs::copy_file(executable_directory().value()/"character_studio/LICENSES/GOOGLE_GNM.txt",license);
            const auto archive=out/"head.naneportrait";
            created.push_back(archive);
            dev.workspace->archive(portrait,archive,false);
            s.package_.portrait_source=std::make_shared<ArchivedPortrait>(archive);
            s.package_.gnm_head=s.package_.portrait_source->head();
            identity_head=s.package_.gnm_head;
            return true;
        }
        const auto copy = [&](const Path& p) {
            if (!fs::is_regular_file(fs::symlink_status(p))) throw std::runtime_error("Unexpected portrait file.");
            const auto destination = out / p.filename();
            fs::copy_file(p, destination);
            created.push_back(destination);
        };
        copy(executable_directory().value() / "character_studio/LICENSES/GOOGLE_GNM.txt");
        for (const auto& item : fs::directory_iterator(portrait))
            if (item.path().filename() != "head.naneasset.json") copy(item.path());
        copy(portrait / "head.naneasset.json");
        s.package_.gnm_head = out / "head.naneasset.json";
        identity_head = s.package_.gnm_head;
        return true;
    } catch (const std::exception& e) {
        std::error_code ec;
        for (const auto& file : created) fs::remove(file, ec);
        if (!out.empty()) fs::remove(out, ec);
        error = e.what();
        return false;
    }
}

void draw_head_sliders(CharacterFaceParams& face, CharacterToolFrameActions& actions) {
    const auto slider = [&](const char* name, float& value, float lo = 0.f, float hi = 1.f) {
        const auto edit = studio::parameter(name, &value, lo, hi);
        actions.mark_dirty |= edit.changed;
        actions.rebuild_preview |= edit.finished;
    };
    slider("Head Scale", face.head_scale, .75f, 1.30f);
    slider("Jaw Width", face.jaw_width);
    slider("Chin Length", face.chin_length);
    slider("Cheekbones", face.cheekbone_prominence);
    slider("Brow Ridge", face.brow_ridge);
    slider("Nose Length", face.nose_length);
    slider("Nose Width", face.nose_width);
    slider("Eye Size", face.eye_size);
    slider("Eye Spacing", face.eye_spacing);
    slider("Mouth Width", face.mouth_width);
    slider("Lip Fullness", face.lip_fullness);
    if (ImGui::SmallButton("Reset shape")) {
        const auto eyes = face.eye_color;
        face = {};
        face.eye_color = eyes;
        actions.mark_dirty = actions.rebuild_preview = true;
    }
}

bool StudioMotion::edit_identity(CharacterStudioShell& s, const Json& options) {
    if (process) return false;
    if (!editable_identity) {
        last_error = "Choose an editable Studio GNM portrait.";
        return false;
    }
    auto next = options.value("reset", false) ? Identity{} : applied_identity;
    if (options.contains("seed")) {
        const auto& value = options.at("seed");
        if (!value.is_number_integer() || value.get<double>() < 0 || value.get<double>() > 2147483647.)
            throw std::runtime_error("Seed must be an integer from 0 to 2147483647.");
        next.seed = value.get<int>();
        if (next.blend == 0.f) next.blend = 1.f;
    }
    next.blend = options.value("blend", next.blend);
    if (!(next.blend >= 0.f && next.blend <= 1.f)) throw std::runtime_error("Invalid GNM blend.");
    if (options.contains("adjustments")) {
        const auto& values = options.at("adjustments");
        if (!values.is_array() || values.size() != next.adjustments.size())
            throw std::runtime_error("Expected exactly 253 GNM adjustments.");
        values.get_to(next.adjustments);
    }
    if (options.contains("index")) {
        const auto& index = options.at("index");
        if (!index.is_number_integer() || index.get<double>() < 0 || index.get<double>() >= 253)
            throw std::runtime_error("Expected GNM index 0 to 252.");
        next.adjustments[index.get<std::size_t>()] = options.at("offset").get<float>();
    }
    if (std::ranges::any_of(next.adjustments, [](float x){ return !(x >= -3.f && x <= 3.f); }))
        throw std::runtime_error("Use GNM offsets from -3 to 3.");
    return start(s, {{"action","face_identity"}, {"seed",next.seed}, {"blend",next.blend},
                     {"adjustments",next.adjustments}});
}

void StudioMotion::identity_panel(CharacterStudioShell& s) {
    if (!studio::section("GNM identity")) return;
    if (!editable_identity) {
        ImGui::TextWrapped("Seed editing requires a head generated by Studio.");
        return;
    }
    if (!gnm_ready) ImGui::TextDisabled("Install the Google face models to edit seeds.");
    ImGui::BeginDisabled(process || !gnm_ready);
    auto& edit = identity_edit;
    bool preview = false;
    studio::property("Seed");
    ImGui::SetNextItemWidth(std::max(64.f, ImGui::GetContentRegionAvail().x - 102.f));
    if (ImGui::InputInt("##gnm-seed", &edit.seed, 0, 0)) {
        edit.seed = std::max(0, edit.seed);
        if (edit.blend == 0.f) edit.blend = 1.f;
    }
    preview |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    if (ImGui::Button("New seed", {-1,0})) {
        edit.seed = static_cast<int>((std::uint32_t(edit.seed)*1664525u + 1013904223u) & 0x7fffffffu);
        if (edit.blend == 0.f) edit.blend = 1.f;
        preview = true;
    }
    preview |= studio::parameter("Seed blend", &edit.blend, 0.f, 1.f).finished;
    if (ImGui::SmallButton("Original shape")) { edit = {}; preview = true; }
    ImGui::SameLine();
    ImGui::TextDisabled("0 = original, 1 = seed");
    if (ImGui::TreeNode("GNM coefficients (253)")) {
        ImGui::TextDisabled("Offsets from the blended shape");
        constexpr int starts[]{0,170,173,253};
        constexpr const char* names[]{"head", "eyes", "teeth"};
        ImGui::SetNextItemWidth(105.f);
        if (ImGui::Combo("##group", &identity_group, "Head\0Eyes\0Teeth\0")) identity_page = 0;
        const int begin = starts[identity_group], count = starts[identity_group+1] - begin;
        const int pages = (count+5)/6;
        if (pages > 1) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.f);
            int page_number = identity_page+1;
            if (ImGui::SliderInt("##page", &page_number, 1, pages, "Page %d", ImGuiSliderFlags_AlwaysClamp))
                identity_page = page_number-1;
        }
        for (int i = identity_page*6; i < std::min(count,identity_page*6+6); ++i) {
            char label[24]{};
            std::snprintf(label, sizeof(label), "%s_%03d", names[identity_group], i);
            preview |= studio::parameter(label, &edit.adjustments[begin+i], -3.f, 3.f).finished;
        }
        if (ImGui::SmallButton("Clear offsets")) { edit.adjustments = {}; preview = true; }
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    if (preview && !process && gnm_ready &&
        !edit_identity(s, {{"seed",edit.seed},{"blend",edit.blend},{"adjustments",edit.adjustments}}))
        edit = applied_identity;
}

bool StudioMotion::build_body(CharacterStudioShell& s, const Json& params, std::string slug, std::string name) {
    if (process) { last_error = "Finish or cancel the current job."; return false; }
    if (slug.empty() && (!has_body || profile_path.empty())) {
        last_error = "Open an editable GNM Body first. In Dev V2, restore its .nanestudio archive or use new_character.";
        return false;
    }
    if (!params.is_object()) { last_error = "Expected GNM Body parameters."; return false; }
    Json merged = slug.empty() ? Json(body) : Json::object();
    merged.update(params);
    return start(s, {{"action","body"},{"slug",slug},{"name",name},{"params",merged},{"revision",s.package_revision_}});
}

void StudioMotion::body_panel(CharacterStudioShell& s, bool properties) {
    const bool face = page == StudioPanel::face;
    auto& p = body_edit;
    bool apply = false;
    ImGui::BeginDisabled(process || profile_path.empty());
    auto slider = [&](const char* label, float& v, float lo=-1.f, float hi=1.f) {
        apply |= studio::parameter(label,&v,lo,hi).finished;
    };
    auto seed_control = [&](int& value, float& variation) {
        studio::property(face ? "Face seed" : "Body seed");
        ImGui::SetNextItemWidth(std::max(64.f, ImGui::GetContentRegionAvail().x-102.f));
        if (ImGui::InputInt("##seed",&value,0,0)) value = std::max(0,value);
        apply |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SameLine();
        if (ImGui::Button("New seed",{-1,0})) {
            value = static_cast<int>((std::uint32_t(value)*1664525u+1013904223u)&0x7fffffffu);
            if (!variation) variation = .68f;
            apply = true;
        }
        slider("Variation",variation,0.f,1.f);
    };
    ImGui::PushID(face ? "BodyFace" : "BodyShape");
    if (face && has_portrait) {
        slider("Head size",p.head);
    } else if (face) {
        if (studio::section("GNM Body   /   Face")) {
            seed_control(p.face_seed,p.face_variation);
            slider("Head size",p.head);
            for (const auto& [label,color] : {std::pair{"Skin",p.skin.data()},std::pair{"Eyes",p.eyes.data()},
                                              std::pair{"Hair",p.hair.data()}}) {
                ImGui::ColorEdit3(label,color,ImGuiColorEditFlags_NoInputs);
                apply |= ImGui::IsItemDeactivatedAfterEdit();
            }
        }
    } else if (!properties) {
        if (studio::section("GNM Body   /   Identity")) {
            seed_control(p.seed,p.variation);
            slider("Height (m)",p.height,1.40f,2.15f);
            const bool reset_body=ImGui::SmallButton("Reset body");
            ImGui::SameLine();
            const bool slim=ImGui::SmallButton("Slim");
            ImGui::SameLine();
            const bool athletic=ImGui::SmallButton("Athletic");
            ImGui::SameLine();
            const bool broad=ImGui::SmallButton("Broad");
            if (reset_body || slim || athletic || broad) {
                Body reset;
                if (!reset_body) {
                    reset.seed=p.seed;
                    reset.variation=p.variation;
                    reset.height=p.height;
                    reset.shoulders=slim ? -.26f : athletic ? .62f : .85f;
                    reset.waist=slim ? -.53f : athletic ? -.28f : .57f;
                    reset.chest=slim ? -.34f : athletic ? .35f : .67f;
                    reset.arms=slim ? -.4f : .56f;
                    reset.thighs=slim ? -.33f : .26f;
                    reset.calves=slim ? -.24f : .28f;
                    reset.hips=broad ? .35f : 0.f;
                }
                reset.face_seed=p.face_seed;
                reset.face_variation=p.face_variation;
                reset.face_pca=p.face_pca;
                reset.head=p.head;
                reset.skin=p.skin;
                reset.hair=p.hair;
                reset.eyes=p.eyes;
                reset.base_top=p.base_top;
                reset.base_bottom=p.base_bottom;
                p=reset;
                apply=true;
            }
            ImGui::TextDisabled("Presets reset proportions and PCA offsets");
            if (!has_portrait && ImGui::SmallButton("Rebuild default materials"))
                start(s,{{"action","body"},{"params",body},{"refresh_materials",true},
                         {"revision",s.package_revision_}});
        }
        if (studio::section("Frame")) {
            slider("Shoulders",p.shoulders);
            slider("Torso length",p.torso);
            slider("Neck length",p.neck);
            slider("Pelvis width",p.pelvis);
        }
    } else {
        if (studio::section("Volume")) {
            slider("Chest",p.chest);
            slider("Waist",p.waist);
            slider("Hips",p.hips);
            slider("Arms",p.arms);
            slider("Thighs",p.thighs);
            slider("Calves",p.calves);
        }
        if (studio::section("Limbs")) {
            slider("Upper arm",p.upper_arm);
            slider("Forearm",p.forearm);
            slider("Thigh length",p.thigh);
            slider("Shin length",p.shin);
            slider("Hand size",p.hands);
            slider("Foot size",p.feet);
        }
    }
    if (properties && !(face && has_portrait) &&
        studio::section(face ? "Face PCA offsets (100)" : "Body PCA offsets (100)", false)) {
        auto& index = face ? face_page : body_page;
        auto& values = face ? p.face_pca : p.body_pca;
        ImGui::SliderInt("Page",&index,1,10,"%d / 10",ImGuiSliderFlags_AlwaysClamp);
        for (int i=(index-1)*10; i<index*10; ++i) {
            char label[32]{};
            std::snprintf(label,sizeof(label),"%s_%03d",face ? "face" : "body",i);
            slider(label,values[i],-3.f,3.f);
        }
        if (ImGui::SmallButton("Clear offsets")) { values={}; apply=true; }
    }
    ImGui::PopID();
    ImGui::EndDisabled();
    if (profile_path.empty()) ImGui::TextWrapped("Open the editable project character. Dev V2 needs its .nanestudio archive.");
    if (apply && !process && !build_body(s,p)) p=body;
}

void StudioMotion::face_panel(CharacterStudioShell& s) {
    ImGui::BeginDisabled(process != nullptr);
    const bool installed = body_ready && glr_ready && gmr_ready;
    if (studio::section("Google face models   /   v4", !installed)) {
        const auto status = [](bool ready, const char* label) {
            ImGui::TextColored(ready ? studio::blue : studio::muted, "%-9s", ready ? "Installed" : "Missing");
            ImGui::SameLine();
            ImGui::TextUnformatted(label);
        };
        status(gnm_ready, "GNM Head + OpenXR   /   Shape");
        status(body_ready, "GNM Body   /   Character");
        status(gmr_ready, "GMR   /   Photo");
        status(glr_ready, "GLR Small + YuNet   /   Tracking");
        if (studio::action(installed ? "Verify models" : "Install all models   /   2.07 GB"))
            start(s, {{"action","face_setup"}});
        ImGui::TextDisabled("Local processing   /   No account needed");
    }
    if (studio::section(has_body ? "GNM Head on Body" : s.imported_ ? "Replace head" : "Create head")) {
        if (s.imported_) {
            if (ImGui::Button("Use saved GNM head...", {-1,0})) {
                auto p = pick(s.window_.handle, L"Studio GNM head\0head.naneasset.json\0",
                              s.project_directory_ / "characters/heads");
                if (!p.empty()) start(s, {{"action","face_head"},{"source",utf8(p)}});
            }
            if (has_portrait || !s.package_.gnm_head.empty()) {
                if (ImGui::Button("Restore original head", {-1,0})) {
                    try { restore_import(s); }
                    catch (const std::exception& e) { last_error = e.what(); }
                }
                if (!pending_import(s) && !s.package_.gnm_head.empty()) {
                    if (ImGui::SmallButton("Copy game model path"))
                        ImGui::SetClipboardText(utf8(game_model(s)).c_str());
                }
            }
            if (has_body) ImGui::TextWrapped(has_portrait ?
                "GNM Head active. Edit its seed and 253 coefficients in Properties." :
                "Fit a photo or reuse a saved portrait. The body stays editable.");
            else ImGui::TextWrapped("Save updates the game model at its existing path and keeps the original rig. Reopen it here to edit GNM and animate the face.");
        }
        ImGui::BeginDisabled(!gnm_ready);
        if (ImGui::Button("New GNM head"))
            start(s, {{"action","face_head"}});
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!gnm_ready || !glr_ready || !gmr_ready);
        if (ImGui::Button("From photo or video frame...", {-1,0})) {
            auto p = pick(s.window_.handle,
                L"Portrait or video\0*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.mp4;*.mov;*.m4v;*.avi;*.mkv;*.webm\0",
                s.project_directory_);
            if (!p.empty()) start(s, {{"action","face_head"},{"source",utf8(p)},{"photo_color",photo_color},
                                      {"neutral_seconds",neutral_seconds}});
        }
        ImGui::EndDisabled();
        ImGui::Checkbox("Use photo colors", &photo_color);
        ImGui::TextWrapped("Use one frontal face. For video, set Neutral at below to choose the frame.");
    }
    if (studio::section("Facial animation from video")) {
        if (!face_supported(s)) {
            ImGui::TextWrapped("Replace the head with GNM to enable facial animation.");
        } else {
            ImGui::TextDisabled("%s", s.active_skeleton().find_bone_index("morph:jaw_drop") >= 0 ?
                "GNM   /   OpenXR expressions and gaze" : "Studio   /   Simplified facial bones");
            studio::property("Take");
            ImGui::InputText("##face-take",face_title.data(),face_title.size());
            studio::property("Neutral at");
            ImGui::DragFloat("##neutral", &neutral_seconds, .03f, 0.f, 600.f, "%.2f s",ImGuiSliderFlags_AlwaysClamp);
            studio::parameter("Intensity",&face_gain,.25f,2.f);
            if (studio::action("Import video & play...",gnm_ready && glr_ready && face_title[0])) {
                const auto video = pick(s.window_.handle,L"Video\0*.mp4;*.mov;*.m4v;*.avi;*.mkv;*.webm\0",s.project_directory_);
                if (!video.empty()) start(s, {{"action","face_video"},{"name",face_title.data()},
                    {"source",utf8(video)},{"gain",face_gain},{"neutral_seconds",neutral_seconds}});
            }
            ImGui::TextWrapped("Zero uses the first clear face. Import saves a separate take without video or audio.");
        }
    }
    ImGui::EndDisabled();
}

void StudioMotion::detect() {
    native = backend == 2 || (!backend && gpu >= 0);
    if (!native || (version == 2 && model)) version = 0;
    const std::string tag = model ? "seed" : "rp";
    model_key = (native ? "nvidia_" : "cpp_") + tag + "_" + versions[version];
    const auto default_path = native ? local() / "nvidia-e1c219c9/models" /
        (std::string("Kimodo-SOMA-") + (model ? "SEED-" : "RP-") + versions[version]) :
        cpp_weights() / ("kimodo-soma-" + tag + "-v1.1-f32.gguf");
    assign(model_path, field(config, model_key.c_str(), utf8(default_path)));
    check_model();
}

void StudioMotion::check_model() {
    // Read the live field, including a path pasted since the last Detect.
    // Only check on user actions. The render loop uses the cached status for display.
    model_error.clear();
    ready=false;
    if (native && gpu<0) {
        model_error="No compatible CUDA GPU. Choose Auto or kimodo.cpp.";
        return;
    }
    std::string_view text(model_path.data());
    const auto first_char=text.find_first_not_of(" \t\r\n\"");
    if (first_char==std::string_view::npos) {
        model_error="Select a model with Browse or click Download.";
        return;
    }
    text=text.substr(first_char,text.find_last_not_of(" \t\r\n\"")-first_char+1);
    auto selected=path(text).lexically_normal();
    if (native && selected.filename()=="config.yaml") selected=selected.parent_path();
    if (!native) {
        std::error_code ec;
        if (fs::is_directory(selected,ec))
            selected/=model ? "kimodo-soma-seed-v1.1-f32.gguf" : "kimodo-soma-rp-v1.1-f32.gguf";
    }
    assign(model_path,utf8(selected));
    const auto require=[&](const Path& p) {
        if (file(p)) return true;
        model_error="Missing or unreadable file: "+utf8(p)+". Use Browse or Download.";
        return false;
    };
    if (native) {
        ready=require(selected / "config.yaml") && require(local() / "nvidia-e1c219c9/venv/Scripts/python.exe");
        return;
    }
    if (!require(selected)) return;
    const auto weights=file(selected.parent_path()/"Llama-3-Kimodo-Q8_0.gguf") ?
        selected.parent_path() : cpp_weights();
    if (!require(weights/"Llama-3-Kimodo-Q8_0.gguf") || !require(weights/"tokenizer.gguf")) return;
    ready=file(home()/"kimodo.dll") || file(executable_directory().value()/"character_studio/motion/cpp/kimodo.dll");
    if (!ready) model_error="Missing kimodo.dll. Restore the Studio runtime or set KIMODO_HOME.";
}

const char* StudioMotion::generation_hint() const noexcept {
    if (process) return "Waiting for the current task. Use Cancel to stop it.";
    if (!supported) return "Choose a SOMA or Studio character to generate motion.";
    if (std::string_view(prompt.data()).find_first_not_of(" \t\r\n")==std::string_view::npos)
        return "Enter a motion prompt above.";
    if (std::string_view(title.data()).find_first_not_of(" \t\r\n")==std::string_view::npos)
        return "Enter a name for the new take.";
    return nullptr;
}
void StudioMotion::remember() {
    config["enabled"] = enabled;
    config["backend"] = backend == 2 ? "nvidia" : backend == 1 ? "cpp" : "auto";
    config["model"] = model ? "seed" : "rp";
    config["version"] = versions[version];
    config[model_key] = model_path.data();
    try {
        const auto target = preferences();
        fs::create_directories(target.parent_path());
        const auto staging = target.parent_path() / (std::to_string(GetCurrentProcessId()) + ".tmp");
        write(staging, config);
        fs::rename(staging, target);
    } catch (const std::exception& e) { last_error = e.what(); }
}
StudioMotion::Json StudioMotion::generation(std::string action) const {
    return {{"action", action}, {"name", title.data()}, {"model", model ? "seed" : "rp"},
        {"backend", native ? "nvidia" : "cpp"}, {"gpu", gpu}, {"model_path", model_path.data()},
        {"version", versions[version]}, {"prompt", prompt.data()}, {"frames",frames}, {"steps",steps}, {"seed",seed}};
}

void StudioMotion::scan(CharacterStudioShell& s) {
    const auto& root = s.project_directory_;
    trash = read_character_trash(root);
    const auto assets = root / "assets";
    project = field(read(root / "project.naneproject.json"), "name", utf8(root.filename()));
    const auto manifest = read(root / "art/characters/studio.json");
    sources = manifest.contains("sources") && manifest["sources"].is_object() ? manifest["sources"] : Json::object();
    preferred = assets / path(field(manifest, "preferred"));
    std::error_code ec;
    if (dev.workspace) {
        const auto archives=root/"art/studio/characters";
        for (fs::directory_iterator item(archives,ec); !ec && item!=fs::directory_iterator(); item.increment(ec)) {
            const auto& file=item->path();
            if (file.extension()!=".nanestudio" || !fs::is_regular_file(item->symlink_status(ec))) continue;
            const auto name=file.stem();
            const auto entry=assets/"characters"/name/(name.wstring()+L".naneasset.json");
            if (std::ranges::find(trash,CharacterTrashEntry{entry.lexically_relative(root),true})!=trash.end()) continue;
            const auto profile=dev.local(entry).parent_path()/(name.wstring()+L".studio.json");
            s.project_characters_.push_back({entry,field(read(profile),"name",utf8(name))});
        }
    }
    fs::recursive_directory_iterator it(assets, fs::directory_options::skip_permission_denied, ec);
    for (; !dev.workspace && !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        auto p = it->path();
        if (it->is_directory(ec)) {
            if (p.filename() == "_studio_versions" || (GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                it.disable_recursion_pending();
            continue;
        }
        if (!ImportedCharacter::accepts(p) || it->is_symlink(ec)) continue;
        const auto stem = p.stem().stem();
        const auto name = utf8(stem);
        const auto lod = name.rfind("_lod");
        if (lod != std::string::npos && lod+4 < name.size() && name.find_first_not_of("0123456789", lod+4) == std::string::npos) continue;
        const auto meta = read(p);
        const auto skin = path(field(meta, "skeleton"));
        if (skin.empty() || !inside(assets, p.parent_path()/skin)) continue;
        const auto recipe = p.parent_path() / "source" / (stem.wstring() + L".nanechar.json");
        if (file(recipe) && (file(root / "characters" / recipe.filename()) ||
                            trashed_package(root,recipe.filename()))) continue;
        if (std::ranges::find(trash,CharacterTrashEntry{p.lexically_relative(root),true}) != trash.end()) continue;
        if (!humanoid(p.parent_path()/skin) && !file(recipe) && p.parent_path().parent_path() != assets / "characters") continue;
        const auto profile = read(p.parent_path() / (stem.wstring() + L".studio.json"));
        s.project_characters_.push_back({p, field(profile, "name", name)});
    }
    std::ranges::sort(s.project_characters_, [&](const auto& a, const auto& b) {
        if ((a.path == preferred) != (b.path == preferred)) return a.path == preferred;
        return a.label < b.label;
    });
    shared.clear();
    if (auto keys = manifest.find("key_arrays"); keys != manifest.end() && keys->is_array()) {
        for (auto j : *keys) {
            auto key = field(j, "key");
            auto src = root / path(field(j, "source"));
            if (key.empty() || !inside(root, src) || !file(src)) continue;
            j["source"] = utf8(src);
            j["action"] = "keys";
            j["name"] = "Game / " + key;
            shared.push_back({j["name"],j});
        }
    }
    const auto library = [&](const Path& folder, const std::string& group) {
        if (!inside(root,folder)) return;
        const auto data = read(folder / "takes.json");
        const auto& jobs = data.contains("takes") && data["takes"].is_object() ? data["takes"] : data;
        const auto state = read(folder / "status.json");
        const auto comparison = state.find("comparison_only");
        if (!jobs.is_object()) return;
        for (const auto& [name,settings] : jobs.items()) {
            const auto src = folder / path(name + ".npz");
            if (!settings.is_object() || !inside(folder,src) || !file(src)) continue;
            const bool alternate = comparison != state.end() && comparison->is_array() &&
                std::find(comparison->begin(),comparison->end(),name) != comparison->end();
            const auto label = (alternate ? "Compare" : group) + " / " + name;
            auto options = settings;
            const auto model_name=lower(field(options,"model"));
            if (model_name.starts_with("kimodo-soma-"))
                options["model"] = model_name.contains("seed") ? "seed" : "rp";
            shared.push_back({label, {{"source",utf8(src)}, {"action","npz"}, {"name",label}, {"settings",options}}});
        }
    };
    library(root / path(field(manifest,"takes","art/characters/performance")), "SOMA");
    if (manifest.contains("libraries") && manifest["libraries"].is_object())
        for (const auto& [group,dir] : manifest["libraries"].items())
            if (dir.is_string()) library(root/path(dir.get<std::string>()),group);
    reference_scenes.clear();
    if (manifest.contains("cascadeur") && manifest["cascadeur"].is_array()) {
        for (const auto& item : manifest["cascadeur"]) if (item.is_string()) {
            const auto p=root/path(item.get<std::string>());
            if (p.extension()==".casc" && inside(root,p) && file(p)) reference_scenes.push_back(p);
        }
    }
}

void StudioMotion::attach(CharacterStudioShell& s) {
    current.clear();
    takes.clear();
    removed.clear();
    last_export.clear();
    last_soma.clear();
    exchanges.clear();
    rigs.clear();
    const auto& root = s.project_directory_;
    const auto base = s.imported_ ? root / "assets" : root / "characters";
    binary_project = s.imported_ && binary_store(root);
    const auto rel = s.character_path_.lexically_relative(base);
    directory.clear();
    source = Json::object();
    profile_path.clear();
    const auto local=dev.local(s.character_path_);
    if (s.imported_ && inside(base,s.character_path_) && (!binary_project || inside(dev.assets(),local))) {
        profile_path = local.parent_path() / (local.stem().stem().wstring()+L".studio.json");
        auto link = sources.find(utf8(rel));
        if (link != sources.end() && link->is_object()) source = *link;
        const auto data = read(local.parent_path() / "source.json");
        if (data.is_object() && field(data,"skeleton")=="SOMA-30") source.update(data);
        auto overrides = read(profile_path);
        if (overrides.is_object()) source.update(overrides);
    }
    if (!rel.empty() && *rel.begin() != "..") {
        directory = root / "characters/motion" / (s.imported_ ? "models" : "packages") / rel.parent_path() / rel.stem().stem();
    }
    if (s.imported_) {
        s.package_.identity.display_name=field(source,"name",s.package_.identity.display_name);
        if (!pending_import(s)) {
            bind_imported_head(s, s.imported_->root/path(s.imported_->model));
            transfer_source.clear();
            transfer_reference.clear();
            transfer_sections.clear();
            target_sections.clear();
            transfer_report.clear();
            const auto link=publication.value("link",Json::object());
            fit_by_bones=field(link,"mode")=="bones";
            keep_target_weights=link.value("keep_weights",true);
            source_materials=link.value("source_materials",false);
            fold_poses=link.value("fold_poses",Json::array());
            if (!fold_poses.is_array() || fold_poses.size()>8) fold_poses=Json::array();
        }
    }
    assign(display_name,s.package_.identity.display_name);
    std::error_code ec;
    if (!directory.empty() && inside(root,directory)) {
        try {
            const auto view = binary_project ? binary_view(base) : nullptr;
            if (view) list_stored_takes(*view,directory.lexically_relative(root),takes,last_error);
            removed = removed_clips(root,directory,view);
        }
        catch (const std::exception& e) { last_error = e.what(); }
        auto newest=fs::file_time_type::min();
        for (fs::directory_iterator it(directory,ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const auto& p = it->path();
            if (!inside(directory,p)) continue;
            if (file(p / "edit.fbx") && inside(directory,p/"edit.fbx")) {
                exchanges.push_back(p / "edit.fbx");
                std::error_code error;
                const auto modified=fs::last_write_time(exchanges.back(),error);
                if (last_export.empty() || (!error && modified>newest)) {
                    last_export=exchanges.back();
                    newest=modified;
                }
            }
            if (file(p / "take.naneanim")) {
                const auto label = "Saved / " + utf8(p.filename());
                if (std::ranges::find(takes,label,&Take::label)!=takes.end()) continue;
                takes.push_back({label, {{"action","file"},{"name",label},{"source",utf8(p / "take.naneanim")},
                                        {"settings",read(p / "settings.json")}}});
            }
        }
    }
    std::ranges::sort(takes, {}, &Take::label);
    std::ranges::sort(exchanges);
    const auto& bones = s.active_skeleton().bones;
    const bool soma = bones.size()>=30 && bones.front().name=="Hips" && bones[29].name=="RightToeBase";
    const bool legacy = bones.size()==15 && bones.front().name=="hips" && bones.back().name=="R_foot";
    supported = soma || legacy || !s.imported_;
    if (supported) takes.insert(takes.end(),shared.begin(),shared.end());
    sync_selection(s);
}

namespace {
Json bones_json(const CookedSkeletonAsset& skeleton) {
    Json bones = Json::array();
    for (const auto& b : skeleton.bones) {
        const auto t = b.local_bind_translation;
        const auto m = glm::transpose(glm::inverse(b.inverse_bind_matrix));
        Json rows = Json::array();
        for (int i=0; i<4; ++i) rows.push_back({m[i].x,m[i].y,m[i].z,m[i].w});
        bones.push_back({{"name",b.name},{"parent",b.parent_index},{"offset",{t.x,t.y,t.z}},{"bind",rows}});
    }
    return bones;
}
void export_pose(const Path& dir, const Path& asset, const CookedSkeletonAsset& skeleton,
                 const AnimationClip* clip, Json& request) {
    const auto meta = read(asset);
    for (const auto key : {"mesh","skeleton"}) {
        auto src = asset.parent_path() / path(field(meta,key));
        if (!file(src)) throw std::runtime_error("Missing mesh or skin in " + utf8(asset));
        fs::copy_file(src, dir / (std::string(key) == "mesh" ? "mesh.nanemesh" : "mesh.naneskin"));
    }
    const int rate = clip ? static_cast<int>(std::clamp(std::round(clip->ticks_per_second),30.f,120.f)) : 30;
    request["fps"] = rate;
    request["loop"] = !clip || clip->looping;
    const float length = clip ? clip->duration_seconds : 0.f;
    if (!std::isfinite(length) || length > 300.f) throw std::runtime_error("Export up to 300 seconds at once.");
    const int samples = std::max(2,1+static_cast<int>(std::round(length*float(rate))));
    if (samples>18000 || skeleton.bones.size()*static_cast<std::size_t>(samples)>1500000)
        throw std::runtime_error("Trim the clip before exporting this skeleton.");
    std::ofstream stream(dir/"poses.bin", std::ios::binary);
    SkeletonPose pose;
    for (int i=0; i<samples; ++i) {
        if (clip) sample_animation_clip(skeleton,*clip, length*float(i)/float(samples-1),false,pose);
        else set_bind_pose(skeleton,pose);
        compute_skinning_matrices(skeleton,pose);
        stream.write(reinterpret_cast<const char*>(pose.skin_matrices.data()),
                     std::streamsize(pose.active_skin_matrices().size_bytes()));
    }
    stream.close();
    if (!stream) throw std::runtime_error("Cannot write exchange poses.");
}
AnimationClip load_take(const Path& src, const CookedSkeletonAsset& skeleton) {
    AnimationClip clip;
    std::string error;
    if (!load_cooked_anim_file(src,clip,error)) throw std::runtime_error(error);
    if (clip.tracks.empty() || clip.duration_seconds <= 0 || clip.duration_seconds > 600)
        throw std::runtime_error("Expected a nonempty animation up to 600 seconds.");
    for (auto& t : clip.tracks) {
        t.bone_index = skeleton.find_bone_index(t.bone_name);
        if (t.bone_index < 0) throw std::runtime_error("Different skeleton. Missing joint " + t.bone_name);
    }
    return clip;
}

// Interpolate the two cut points in weight space. A Studio jaw rotation is a
// lossy playback approximation and must never replace the captured channels.
AnimationClip trim_face(const AnimationClip& source, float first, float last, float speed, bool loop) {
    AnimationClip clip;
    clip.duration_seconds = (last - first) / speed;
    clip.ticks_per_second = source.ticks_per_second * speed;
    clip.looping = loop;
    clip.tracks.reserve(source.tracks.size());
    for (const auto& track : source.tracks) {
        const auto& keys = track.translations;
        const auto sample = [&](float t) {
            const auto it = std::lower_bound(keys.begin(), keys.end(), t,
                [](const auto& key, float time) { return key.time < time; });
            if (it == keys.begin()) return keys.front().value;
            if (it == keys.end()) return keys.back().value;
            const auto& prev = *(it - 1);
            return glm::mix(prev.value, it->value, (t - prev.time) / (it->time - prev.time));
        };
        auto& dst = clip.tracks.emplace_back();
        dst.bone_index = -1;
        dst.bone_name = track.bone_name;
        dst.translations.reserve(keys.size() + 2);
        dst.translations.push_back({0.F, sample(first)});
        for (const auto& k : keys) {
            const float t = (k.time - first) / speed;
            if (t > dst.translations.back().time && t < clip.duration_seconds)
                dst.translations.push_back({t, k.value});
        }
        dst.translations.push_back({clip.duration_seconds, sample(last)});
    }
    return clip;
}
}

bool StudioMotion::capturing() const noexcept {
    return process && process->capture;
}

void StudioMotion::check_capture_models() {
    const auto root=capture_home();
    for (const std::string mode : {"cpu","directml","cuda"})
        capture_ready[mode]=file(root/(mode+".ready")) &&
            file(root/(mode=="cuda" ? "cuda" : "local")/"Scripts/python.exe") &&
            file(root/"weights/body_s240000.ckpt") && file(root/"weights/vitpose.pth") &&
            file(root/"weights/motion_native77_e774_s292175.ckpt") && file(root/"soma/SOMA_neutral.npz") &&
            (mode!="directml" || (file(root/"directml-v1/Body_4_24.onnx") && file(root/"directml-v1/ViTPose_8_24.onnx")));
}

std::string StudioMotion::capture_device(const std::string& backend_name) const {
    if (backend_name!="auto") return backend_name;
    return capture_cuda>=0 ? "cuda" : capture_dml>=0 ? "directml" : "cpu";
}

bool StudioMotion::start(CharacterStudioShell& s, Json request) {
    if (process) return false;
    last_error.clear();
    try {
        const auto action = field(request,"action");
        const bool face = action.starts_with("face_");
        const bool shape = action == "body";
        const bool setup = action=="gemx_setup";
        if (setup || action=="gemx") {
            const auto mode=capture_device(field(request,"backend","auto"));
            if (mode!="cuda" && mode!="directml" && mode!="cpu")
                throw std::runtime_error("Choose Auto, CPU, DirectML or CUDA.");
            if (mode=="cuda" && capture_cuda<0)
                throw std::runtime_error("No compatible NVIDIA CUDA device. Choose DirectML or CPU.");
            if (mode=="directml" && capture_dml<0)
                throw std::runtime_error("No hardware DXGI adapter. Choose CPU.");
            request["device"]=mode;
            if (mode!="cpu") request["adapter"]=mode=="cuda" ? capture_cuda : capture_dml;
            if (!setup) {
                if (!soma::supported(s.active_skeleton())) throw std::runtime_error("Choose a SOMA character first.");
                const auto video=path(field(request,"source"));
                if (!video.is_absolute() || !file(video)) throw std::runtime_error("Choose a local video file.");
                if (field(request,"name").find_first_not_of(" \r\n\t")==std::string::npos)
                    throw std::runtime_error("Enter a name for the capture.");
                const auto start_time=request.at("start").get<double>();
                const auto duration=request.at("duration").get<double>();
                if (!std::isfinite(start_time) || !std::isfinite(duration) || start_time<0 ||
                    duration<0 || duration>60 || (duration>0 && duration<2./30.))
                    throw std::runtime_error("Use a nonnegative start and 0 or 0.067 to 60 seconds of video.");
                request["revision"]=s.package_revision_;
            }
        }
        if (shape && has_body && field(request,"slug").empty()) {
            const auto source_model=utf8(s.imported_->root/path(s.imported_->model));
            if (!request.contains("refresh_materials")) request["material_source"]=source_model;
            if (has_portrait && !request.contains("restore") &&
                (!request.contains("portrait") || field(request.at("portrait"),"action")=="face_identity"))
                request["previous_body"]=source_model;
        }
        if (face) {
            page = StudioPanel::face;
            if (action == "face_head" || action == "face_identity") {
                if (has_body) {
                    if (profile_path.empty()) throw std::runtime_error("Open the editable GNM Body or restore its .nanestudio archive.");
                    if (action=="face_identity" && !has_portrait)
                        throw std::runtime_error("Attach a GNM Head first or use the Body face seed.");
                    const auto input=path(field(request,"source"));
                    if (ImportedCharacter::accepts(input)) {
                        if (!studio_head(input)) throw std::runtime_error("Select a Studio GNM head.naneasset.json.");
                        request["link"]=utf8(input);
                    }
                    return start(s,{{"action","body"},{"params",body},{"portrait",std::move(request)},
                                    {"revision",s.package_revision_}});
                }
                if (s.imported_) {
                    if (profile_path.empty()) throw std::runtime_error("Open an editable skinned character. In Dev V2 restore its .nanestudio archive.");
                    auto intact=graft_base;
                    if (pending_import(s) && !s.gnm_edit_dir_.dir.empty()) {
                        // A fit and a portrait edit can precede the same Save.
                        // The last published neck still carries the old outfit.
                        const auto staged=s.gnm_edit_dir_.dir/"graft/studio.naneasset.json";
                        const auto meta=read(staged);
                        if (meta.contains("studio_transfer")) {
                            intact=meta.value("studio_gnm",false)?staged.parent_path()/"base/studio.naneasset.json":staged;
                            request["wardrobe_preview"]=meta.at("studio_transfer");
                        }
                    }
                    if (intact.empty() || !file(intact))
                        throw std::runtime_error("The original body is missing. Reopen the source model.");
                    request["body"] = utf8(intact);
                    const auto input = path(field(request,"source"));
                    if (ImportedCharacter::accepts(input)) {
                        if (!studio_head(input)) throw std::runtime_error("Select a Studio GNM head.naneasset.json.");
                        request["link"] = utf8(input);
                    }
                }
                if (action == "face_identity" && !s.package_.gnm_head.empty()) {
                    if (!studio_head(s.package_.gnm_head)) throw std::runtime_error("Expected a Studio GNM portrait.");
                    request["previous"] = utf8(s.package_.gnm_head);
                }
                const auto rgb = [](glm::vec3 v) { return Json::array({v.r,v.g,v.b}); };
                request["skin"] = rgb(s.package_.body.skin_color);
                request["eyes"] = rgb(s.package_.body.face.eye_color);
                request["hair"] = rgb(s.package_.wardrobe.hair_color);
                request["revision"] = s.package_revision_;
            } else if (action == "face_video") {
                if (!face_supported(s)) throw std::runtime_error("Choose a Studio package or a GNM OpenXR model.");
                if (field(request,"name").find_first_not_of(" \r\n\t") == std::string::npos)
                    throw std::runtime_error("Enter a name for the face take.");
            }
        }
        if (action == "install" || action == "generate") {
            if (!enabled) throw std::runtime_error("Enable Kimodo first.");
            if (action=="generate" && !supported) throw std::runtime_error("Choose a SOMA or Studio character first.");
            if (native && gpu < 0) throw std::runtime_error("Choose Auto or kimodo.cpp for this GPU.");
            if (!native) request["weights_dir"]=utf8(cpp_weights());
            if (action == "generate") {
                check_model();
                if (!ready) throw std::runtime_error(model_error);
                request["model_path"]=model_path.data();
            }
        }
        if (!shape && !setup && action != "install" && action != "face_setup" && action != "blend" && action != "keys" && action != "npz" && directory.empty())
            throw std::runtime_error("Open a character in this project before saving a take.");
        std::string error;
        if (!s.motion_dir_.create("nane_motion", error)) throw std::runtime_error(error);
        const auto& dir = s.motion_dir_.dir;
        if (!shape && !face && !setup && action != "install" && action != "blend") request["bones"] = bones_json(s.active_skeleton());
        if (has_body && (action=="generate" || action=="gemx" || action=="npz" || action=="keys"))
            request["gnm_hip_m"]=s.active_skeleton().bones.front().local_bind_translation.y;
        if (action=="export_soma") {
            const auto& rig=s.active_skeleton();
            if (!soma::supported(rig) || current.empty() || field(info,"action")=="face_video")
                throw std::runtime_error("Select a SOMA body take to export.");
            const auto clip=body_preview(rig,false);
            const auto doc=soma::unbake(rig,clip);
            const auto extra=trimmed_soma(clip);
            request["fps"]=std::clamp(float(doc.count()-1)/doc.duration,1.f,480.f);
            request["loop"]=doc.loop;
            request["soma_contacts"]=extra.contacts.empty()?soma::bake(doc,rig,clip).extension.contacts:extra.contacts;
            if (!extra.rotations.empty()) {
                soma::write_detail(dir/"soma77.f32",extra.rotations);
                request["soma77"]=true;
            }
            if (has_body) request["gnm_hip_m"]=rig.bones.front().local_bind_translation.y;
            auto pose=std::make_unique<SkeletonPose>();
            std::ofstream stream(dir/"soma.f32",std::ios::binary);
            for (int i=0;i<doc.count();++i) {
                sample_animation_clip(rig,clip,doc.time(i),false,*pose);
                const auto p=pose->local[0].translation;
                std::array<float,3+4*soma::joints> data{p.x,p.y,p.z};
                for (int b=0;b<soma::joints;++b) {
                    const auto& v=pose->local[b];
                    if (b && glm::distance(v.translation,rig.bones[b].local_bind_translation)>.0001f)
                        throw std::runtime_error("SOMA NPZ supports translation on Hips only. Keep this take as Nane animation.");
                    const auto q=v.rotation;
                    data[3+4*b]=q.x;
                    data[4+4*b]=q.y;
                    data[5+4*b]=q.z;
                    data[6+4*b]=q.w;
                }
                stream.write(reinterpret_cast<const char*>(data.data()),sizeof(data));
            }
            stream.close();
            if (!stream) throw std::runtime_error("Could not write the SOMA pose stream.");
        }
        if (action == "export") {
            const auto& clips = s.preview_clips_;
            const auto it = std::ranges::find(clips,s.preview_clip(),&AnimationClip::name);
            const auto asset = s.imported_ ? s.imported_->root/path(s.imported_->model) :
                s.preview_temp_dir_.dir/"assets"/path(s.preview_model_rel_);
            export_pose(dir,asset,s.active_skeleton(),it == clips.end() ? nullptr : &*it,request);
        }
        if (action == "blend") {
            blend = path(field(request,"source"));
            refreshing = request.contains("update") && request["update"] == true;
            if (refreshing) request["bones"]=bones_json(s.active_skeleton());
            rigs.clear();
        }
        write(dir/"request.json",request);
        auto next = std::make_unique<Process>();
        next->generation = action == "generate";
        next->capture = setup || action=="gemx";
        next->head = shape || action == "fit_target" || action == "face_identity" || action == "face_head";
        next->request = std::move(request);
        next->character = s.character_path_;
        next->run(dir);
        next->started = std::chrono::steady_clock::now();
        process = std::move(next);
        notice = action=="fit_target" ? "Comparing binds and fitting the wardrobe..." :
            shape ? "Building GNM Body..." : building_head() ? "Building GNM head..." :
            generating() ? "Starting Kimodo..." : capturing() ? "Preparing GEM-X..." : "Starting " + action + "...";
        return true;
    } catch (const std::exception& e) {
        last_error = e.what();
        s.set_status(last_error,EditorTone::danger);
        s.motion_dir_.reset();
        return false;
    }
}

void StudioMotion::select(CharacterStudioShell& s, const Take& take) {
    const auto action = field(take.job,"action");
    last_error.clear();
    if (action == "keys" || action == "npz") { start(s,take.job); return; }
    try {
        const TakeReader reader(dev,take);
        AnimationClip clip;
        if (action == "embedded") {
            const auto it = std::ranges::find(s.preview_clips_,take.label,&AnimationClip::name);
            if (it == s.preview_clips_.end()) return;
            clip = *it;
        } else if (take.job.contains("settings") && field(take.job.at("settings"),"action") == "face_video") {
            std::string error;
            if (!read_face_take(reader.source, clip, error))
                throw std::runtime_error(error);
            s.preview_facial_ = {};
        } else clip = load_take(reader.source,s.active_skeleton());
        auto settings = take.job.contains("settings") ? take.job.at("settings") : Json::object();
        if (!settings.is_object()) settings = Json::object();
        auto data=take_extension(settings,reader,clip,s.active_skeleton());
        if (!reader.source.empty() && settings.value("soma77",false))
            soma::apply_detail(clip,s.active_skeleton(),data.rotations);
        original = std::move(clip);
        soma_data=std::move(data);
        current = take.label;
        info = std::move(settings);
        first = 0;
        last = original.duration_seconds;
        speed = 1;
        loop = original.looping;
        in_place = field(info,"action")=="generate" ||
            (action != "embedded" && !current.starts_with("Game / ") && !current.starts_with("Saved / "));
        assign(title,utf8(path(current).filename()) + "_edit");
        update_preview(s);
        s.preview_paused_ = false;
        page = StudioPanel::animations;
    } catch (const std::exception& e) { last_error = e.what(); }
}

void StudioMotion::layer_face(CharacterStudioShell& s, const std::string& label) {
    last_error.clear();
    try {
        if (!has_body || current.empty() || original.tracks.empty() || field(info,"action")=="face_video")
            throw std::runtime_error("Select a body motion on a GNM Body character.");
        const auto it=std::ranges::find(takes,label,&Take::label);
        if (it==takes.end() || removed.contains(label) || !it->job.contains("settings") ||
            field(it->job.at("settings"),"action")!="face_video")
            throw std::runtime_error("Select a saved face video take.");
        AnimationClip capture;
        std::string error;
        const TakeReader reader(dev,*it);
        if (!read_face_take(reader.source,capture,error)) throw std::runtime_error(error);
        // Align the start of each take. Keep the last expression if the
        // recording is shorter. Never modify either library asset.
        auto overlay=trim_face(capture,0.f,original.duration_seconds,1.f,loop);
        if (!bind_face_take(s.active_skeleton(),overlay,error)) throw std::runtime_error(error);
        std::erase_if(original.tracks,[](const auto& track){return track.bone_name.starts_with("morph:");});
        for (auto& track : overlay.tracks) original.tracks.push_back(std::move(track));
        info["face_layer"]=label;
        update_preview(s);
        s.set_preview_paused(false);
        notice="Face layered on body. Save as copy to keep both tracks.";
    } catch (const std::exception& e) { last_error=e.what(); }
}

void StudioMotion::update_preview(CharacterStudioShell& s) {
    if (original.tracks.empty()) return;
    auto& clips = s.preview_clips_;
    if (!clips.empty() && clips.back().name.starts_with("Preview / ")) clips.pop_back();
    const auto& skeleton = s.active_skeleton();
    if (field(info,"action") == "face_video") {
        auto clip = trim_face(original, first, last, speed, loop);
        if (!bind_face_take(skeleton, clip, last_error)) {
            current.clear();
            sync_selection(s);
            return;
        }
        clip.name = "Preview / " + current;
        clips.push_back(std::move(clip));
        s.set_preview_clip(clips.back().name);
        s.set_preview_time(0.f);
        s.preview_matching_ = false;
        s.bind_pose_override_ = false;
        return;
    }
    auto& clip=clips.emplace_back(body_preview(skeleton,in_place));
    s.set_preview_clip(clip.name);
    s.set_preview_time(0.f);
    s.preview_matching_ = false;
    s.bind_pose_override_ = false;
}

AnimationClip StudioMotion::body_preview(const CookedSkeletonAsset& skeleton,bool stationary) {
    // A change in detail tier or hair can move the morph block in the rig.
    for (auto& track : original.tracks)
        track.bone_index = skeleton.find_bone_index(track.bone_name);
    AnimationClip clip;
    clip.name = "Preview / " + current;
    clip.ticks_per_second = std::clamp(original.ticks_per_second,1.f,480.f) * speed;
    clip.duration_seconds = (last-first)/speed;
    clip.looping = loop;
    for (auto event : original.events) if (event.time_seconds>=first && event.time_seconds<=last) {
        event.time_seconds = (event.time_seconds-first)/speed;
        clip.events.push_back(std::move(event));
    }
    // Keep all authored keys. Only sample the two boundaries of a trimmed interval.
    SkeletonPose a,b;
    sample_animation_clip(skeleton,original,first,false,a);
    sample_animation_clip(skeleton,original,last,false,b);
    for (const auto& track : original.tracks) {
        if (track.bone_index < 0 || std::size_t(track.bone_index) >= skeleton.bones.size()) continue;
        const auto idx = std::size_t(track.bone_index);
        auto& t = clip.tracks.emplace_back();
        t.bone_index = track.bone_index;
        t.bone_name = track.bone_name;
        const auto trim = [&](const auto& source, auto& target, const auto& begin, const auto& end) {
            if (source.empty()) return;
            target.reserve(source.size()+2);
            target.push_back({0.f,begin});
            for (const auto& k : source) if (k.time>first && k.time<last)
                target.push_back({(k.time-first)/speed,k.value});
            target.push_back({clip.duration_seconds,end});
        };
        trim(track.translations,t.translations,a.local[idx].translation,b.local[idx].translation);
        // Saved Kimodo keys use absolute hip height. Preserve the source
        // and rebase only the preview when a new body changes leg length.
        if (has_body && idx==0 && info.contains("gnm_hip_m") && info.at("gnm_hip_m").is_number()) {
            const auto delta=skeleton.bones.front().local_bind_translation.y-info.at("gnm_hip_m").get<float>();
            for (auto& key : t.translations) key.value.y+=delta;
        }
        trim(track.rotations,t.rotations,a.local[idx].rotation,b.local[idx].rotation);
        trim(track.scales,t.scales,a.local[idx].scale,b.local[idx].scale);
        if (stationary && !t.bone_name.starts_with("morph:") &&
            (t.bone_name=="Hips" || t.bone_name=="Pelvis" || skeleton.bones[idx].parent_index<0))
            for (auto& k : t.translations) {
                k.value.x = skeleton.bones[idx].local_bind_translation.x;
                k.value.z = skeleton.bones[idx].local_bind_translation.z;
            }
    }
    return clip;
}

soma::Extension StudioMotion::trimmed_soma(const AnimationClip& clip) const {
    if (soma_data.rotations.empty() && soma_data.contacts.empty()) return {};
    const auto intervals=std::round(clip.duration_seconds*clip.ticks_per_second);
    if (!(intervals>=0 && intervals<soma::max_frames && original.duration_seconds>0))
        throw std::runtime_error("Trim the SOMA motion before saving.");
    return soma_data.slice(first/original.duration_seconds,last/original.duration_seconds,std::max(1,int(intervals))+1);
}

soma::Document StudioMotion::open_layers(const CharacterStudioShell& s) const {
    const auto take=std::ranges::find(takes,current,&Take::label);
    if (take==takes.end() || !current.starts_with("Saved / ") || field(info,"action")!="soma_layers")
        throw std::runtime_error("Select a saved layered take or choose Unbake.");
    if (!take->store_key.empty()) {
        const TakeReader reader(dev,*take);
        const auto key = reader.folder/"layers.soma.studio.json";
        return soma::decode_document(take_metadata(*reader.view,key,128ULL<<20),s.active_skeleton());
    }
    const auto p=path(field(take->job,"source")).parent_path()/"layers.soma.json";
    if (!inside(directory,p)) throw std::runtime_error("Invalid SOMA layer path.");
    return soma::read_document(p,s.active_skeleton());
}

AnimationClip StudioMotion::match_source(const CharacterStudioShell& s,const std::string& name,
                                         soma::Extension& extra) const {
    if (!removed.contains(name)) {
        const auto take=std::ranges::find(takes,name,&Take::label);
        if (take!=takes.end() && field(take->job,"action")=="file") {
            const TakeReader reader(dev,*take);
            auto clip=load_take(reader.source,s.active_skeleton());
            extra=take_extension(take->job.value("settings",Json::object()),reader,clip,s.active_skeleton());
            if (has_body && take->job.contains("settings")) {
                const auto& settings=take->job.at("settings");
                if (settings.contains("gnm_hip_m") && settings.at("gnm_hip_m").is_number())
                    for (auto& t:clip.tracks) if (t.bone_index==0) for (auto& k:t.translations)
                        k.value.y+=s.active_skeleton().bones[0].local_bind_translation.y-settings.at("gnm_hip_m").get<float>();
            }
            return clip;
        }
        const auto clip=std::ranges::find(s.preview_clips_,name,&AnimationClip::name);
        if (clip!=s.preview_clips_.end() && !name.starts_with("Preview / ")) {
            extra=take_extension(Json::object(),{},*clip,s.active_skeleton());
            return *clip;
        }
    }
    throw std::runtime_error("Select a body clip or save the incoming take in the library first.");
}

namespace {
// One publication owns one complete take. Reusing a title creates a new
// revision under a new name, even when a legacy folder still exists.
template<class Emit>
StudioMotion::Take publish_take(const DevCharacters& dev, const Path& directory, const std::string& name,
                                Json settings, Emit emit) {
    const auto library = directory.lexically_relative(dev.project);
    if (!StudioAssetPublication::valid_relative_path(library) || !inside(dev.project,directory))
        throw std::runtime_error("Choose a character inside the project.");
    const auto view = binary_view(dev.project/"assets");
    if (!view) throw std::runtime_error("The motion library store is unavailable.");
    const auto prefix = utf8(library) + "/";
    const auto& assets = view->index().assets;
    std::set<std::string> occupied;
    for (auto it=assets.lower_bound(prefix); it!=assets.end() && it->first.starts_with(prefix); ++it) {
        const auto tail = std::string_view(it->first).substr(prefix.size());
        occupied.insert(fold_asset_name(tail.substr(0,tail.find('/'))));
    }
    const auto slug = take_slug(name);
    for (int i=1; i<=9999; ++i) {
        const auto id = i == 1 ? slug : slug + "_" + std::to_string(i);
        if (occupied.contains(fold_asset_name(id)) || fs::exists(directory/path(id))) continue;
        const auto folder = library/path(id);
        const auto entry = folder/"take.naneanim";
        StudioAssetPublication staging;
        std::string error;
        if (!staging.begin(dev.project/"assets",entry,error) || !staging.binary())
            throw std::runtime_error("Cannot stage a motion take: "+error);
        const auto out = staging.staging_root()/folder;
        fs::create_directories(out);
        emit(out);
        write(out/"settings.studio.json",settings);
        auto take = stored_take(folder,std::move(settings));
        const BinaryPackageUpdate update{take.store_key,{},format_scene_uuid(generate_scene_uuid())};
        if (!publish_binary_package(dev.project,staging.staging_root(),update,error))
            throw std::runtime_error("Cannot publish motion take: "+error);
        return take;
    }
    throw std::runtime_error("Choose a different take name.");
}

// Preserve the worker's original recording alongside its converted clip.
// The importer ignores raw NPZ/FBX inputs. Encode in chunks so staging does
// not need an additional in-memory copy of the entire source.
void archive_motion_source(const Path& source, const Path& target) {
    std::ifstream input(source,std::ios::binary | std::ios::ate);
    const auto size = std::streamoff(input.tellg());
    // The Nane importer limits one input document to 2 GiB.
    if (size < 0 || size > ((1LL<<31)-32)/2 || !input.seekg(0))
        throw std::runtime_error("Cannot archive motion source: "+utf8(source));
    std::ofstream output(target,std::ios::binary);
    output << R"({"bytes_hex":")";
    constexpr char digits[] = "0123456789abcdef";
    std::array<unsigned char,8192> bytes{};
    std::array<char,2*bytes.size()> hex{};
    for (auto left=size; left>0;) {
        const auto n = std::min<std::streamoff>(left,bytes.size());
        if (!input.read(reinterpret_cast<char*>(bytes.data()),n))
            throw std::runtime_error("Incomplete motion source: "+utf8(source));
        for (std::size_t i=0;i<static_cast<std::size_t>(n);++i) {
            hex[2*i] = digits[bytes[i]>>4];
            hex[2*i+1] = digits[bytes[i]&15];
        }
        output.write(hex.data(),2*n);
        left-=n;
    }
    output << R"("})";
    output.close();
    if (!output) throw std::runtime_error("Cannot write motion source archive.");
}

StudioMotion::Take save_stored_clip(const DevCharacters& dev, const Path& directory, const AnimationClip& clip,
                                    const CookedSkeletonAsset& rig, Json settings, const soma::Extension& extra,
                                    const soma::Document* layers = nullptr) {
    const bool face = field(settings,"action")=="face_video";
    if (!extra.rotations.empty()) settings["soma77"]=true;
    return publish_take(dev,directory,clip.name,std::move(settings),[&](const Path& out) {
        if (layers) soma::write_document(out/"layers.soma.studio.json",*layers,rig);
        if (!extra.rotations.empty())
            write(out/"soma77.studio.json",{{"xyzw_f32le_hex",soma::encode_detail_hex(extra.rotations)}});
        const auto target = out/"take.naneanim";
        std::string error;
        if (!write_cooked_anim_file(target,clip,error)) throw std::runtime_error(error);
        if (face) {
            AnimationClip checked;
            if (!read_face_take(target,checked,error)) throw std::runtime_error(error);
        } else static_cast<void>(load_take(target,rig));
    });
}
} // namespace

std::string StudioMotion::save_layers(CharacterStudioShell& s,const StudioSoma& editor) {
    const std::string name=editor.name.data();
    if (directory.empty() || name.find_first_not_of(" \t\r\n")==std::string::npos)
        throw std::runtime_error("Choose a project character and enter a take name.");
    auto clip=editor.result.clip;
    clip.name=name;
    Json settings={{"action","soma_layers"},{"name",name},{"source_clip",editor.label},
        {"loop",clip.looping},{"in_place",false},{"fps",clip.ticks_per_second},{"frames",editor.state.doc.count()}};
    if (has_body) settings["gnm_hip_m"]=s.active_skeleton().bones.front().local_bind_translation.y;
    settings["soma_contacts"]=editor.result.extension.contacts;
    if (binary_project) {
        takes.insert(takes.begin(),save_stored_clip(dev,directory,clip,s.active_skeleton(),std::move(settings),
                                                    editor.result.extension,&editor.state.doc));
        return takes.front().label;
    }
    const auto folder=unique_folder(s.project_directory_,directory,name);
    const auto target=folder/"take.naneanim";
    try {
        if (!editor.result.extension.rotations.empty()) {
            soma::write_detail(folder/"soma77.f32",editor.result.extension.rotations);
            settings["soma77"]=true;
        }
        soma::write_document(folder/"layers.soma.json",editor.state.doc,s.active_skeleton());
        write(folder/"settings.json",settings);
        std::string error;
        if (!write_cooked_anim_file(folder/"take.pending",clip,error)) throw std::runtime_error(error);
        static_cast<void>(load_take(folder/"take.pending",s.active_skeleton()));
        fs::rename(folder/"take.pending",target);
    } catch (...) {
        std::error_code ec;
        for (auto f:{"take.pending","settings.json","layers.soma.json","soma77.f32"}) fs::remove(folder/f,ec);
        fs::remove(folder,ec);
        throw;
    }
    const auto label="Saved / "+utf8(folder.filename());
    takes.insert(takes.begin(),Take{label,{{"action","file"},{"source",utf8(target)},{"settings",settings}}});
    return label;
}

void StudioMotion::save_copy(CharacterStudioShell& s) {
    try {
        if (original.tracks.empty() || directory.empty() || title[0] == 0)
            throw std::runtime_error("Select a clip and enter a name.");
        AnimationClip clip;
        if (field(info,"action") == "face_video") {
            if ((last-first)/speed > 600.F)
                throw std::runtime_error("Trim the face take to 10 minutes or less.");
            clip = trim_face(original, first, last, speed, loop);
        } else {
            update_preview(s);
            clip = s.preview_clips_.back();
        }
        clip.name = title.data();
        const auto extra=trimmed_soma(clip);
        auto settings = info;
        if (!extra.contacts.empty()) settings["soma_contacts"]=extra.contacts;
        if (field(settings,"action")=="soma_layers") settings["action"]="file";
        if (has_body && settings.contains("gnm_hip_m"))
            settings["gnm_hip_m"]=s.active_skeleton().bones.front().local_bind_translation.y;
        settings.update({{"source_clip",current},{"name",clip.name},{"first",first},{"last",last},
                         {"speed",speed},{"loop",loop},{"in_place",in_place}});
        if (binary_project) {
            takes.insert(takes.begin(),save_stored_clip(dev,directory,clip,s.active_skeleton(),std::move(settings),extra));
        } else {
            const auto folder = unique_folder(s.project_directory_,directory,clip.name);
            if (!extra.rotations.empty()) {
                settings["soma77"]=true;
                soma::write_detail(folder/"soma77.f32",extra.rotations);
            }
            write(folder/"settings.json",settings);
            std::string error;
            if (!write_cooked_anim_file(folder/"take.naneanim",clip,error)) throw std::runtime_error(error);
            const auto label = "Saved / " + utf8(folder.filename());
            takes.insert(takes.begin(),Take{label,{{"action","file"},{"source",utf8(folder/"take.naneanim")},{"settings",settings}}});
        }
        select(s,takes.front());
        notice = "Saved " + takes.front().label;
    } catch (const std::exception& e) { last_error = e.what(); }
}

void StudioMotion::poll(CharacterStudioShell& s, ICharacterStudioTool& tool) {
    if (!process || std::chrono::steady_clock::now() < process->next_poll) return;
    process->next_poll = std::chrono::steady_clock::now()+std::chrono::milliseconds(175);
    const auto& dir = s.motion_dir_.dir;
    if (WaitForSingleObject(process->child.get(),0) == WAIT_TIMEOUT) {
        std::ifstream progress(dir/"progress.txt");
        std::string line;
        if (std::getline(progress,line) && line.size()<512) notice = line;
        return;
    }
    auto request = std::move(process->request);
    const bool capture_job=capturing();
    const bool same = process->character == s.character_path_;
    stop();
    auto workspace = std::move(s.motion_dir_);
    const auto& work = workspace.dir;
    try {
        if (!file(work / "result.json")) throw std::runtime_error("Worker exited without output. Check Studio runtime files.");
        const auto result = read(work / "result.json");
        if (result.contains("error")) throw std::runtime_error(field(result,"error"));
        request.erase("bones");
        request.erase("weights_dir");
        const auto action = field(request,"action");
        last_error.clear();
        notice.clear();
        if (action == "gemx_setup") {
            capture_report=result.at("capture");
            check_capture_models();
            notice="GEM-X ready on " + field(capture_report,"device");
            if (capture_report.contains("fallback")) notice+=". "+field(capture_report,"fallback");
        } else if (action == "body") {
            check_face_models();
            if (!same || request.at("revision") != s.package_revision_)
                throw std::runtime_error("Character changed during generation. Your edits were kept.");
            const auto slug = field(request,"slug");
            const auto generated = work/"portrait/body.naneasset.json";
            if (slug.empty()) {
                if (!has_body || !s.imported_) throw std::runtime_error("Reopen the GNM body first.");
                const auto groom=hair::body_design(s.imported_->root/path(s.imported_->model));
                auto garments=tailoring::load_gnm_outfit(s.imported_->root/path(s.imported_->model),
                    unsigned(s.imported_->skeleton.bones.size()));
                if (garments.empty()) {
                    fs::rename(generated,work/"portrait/studio.naneasset.json");
                    fs::rename(work/"portrait",work/"graft");
                } else {
                    // A base layer color edit must not re-simulate an existing fit.
                    auto shape_params=request.at("params");
                    shape_params["base_top"]=body.base_top;
                    shape_params["base_bottom"]=body.base_bottom;
                    if (shape_params!=Json(body)) {
                        auto loaded=load_cooked_model_asset(generated.parent_path(),generated.filename());
                        if (!loaded) throw std::runtime_error(loaded.error().message);
                        tailoring::Simulation sim;
                        sim.set_body(tailoring::mannequin(loaded.value()));
                        // Fit inside out so a resized shell sees the new
                        // surfaces beneath it, irrespective of save order.
                        const auto original_asset=s.imported_->root/path(s.imported_->model);
                        std::optional<tailoring::Body> prior;
                        for (auto slot:tailoring::fitting_order) for (auto& g:garments) {
                            if (g.pattern.slot!=slot) continue;
                            auto pattern=g.pattern;
                            sim.layers(garments,slot);
                            if (pattern.block && !tailoring::measures(*pattern.block).empty()) {
                                if (!prior) {
                                    auto previous=load_cooked_model_asset(original_asset.parent_path(),original_asset.filename());
                                    if (!previous) throw std::runtime_error(previous.error().message);
                                    prior=tailoring::fitting_body(original_asset,previous.value());
                                }
                                const auto drawing=tailoring::portable_pattern(pattern,*prior);
                                pattern=tailoring::fit_pattern(drawing,sim.body());
                                if (tailoring::pattern_json(pattern)==tailoring::pattern_json(g.pattern) &&
                                    !std::ranges::any_of(pattern.panels,[](const auto& panel){return panel.hand!=0;}))
                                    continue;
                                if (g.hand_weights) g.skin=sim.recut(pattern,g.pattern,g.sheet,g.skin,false);
                                else sim.reset(pattern);
                            } else {
                                tailoring::resize(pattern,sim.body().height);
                                sim.reset(pattern,&g);
                            }
                            if (!pattern.formed) for (int i=0;i<48;++i) sim.step(pattern);
                            if (g.hand_weights) {
                                g.pattern=std::move(pattern);
                                g.sheet=sim.sheet();
                                g.drapes.clear();
                            } else g=sim.bake(pattern);
                        }
                    }
                    const auto options=tailoring::export_options(s.imported_->root/path(s.imported_->model));
                    tailoring::stage_gnm(generated,work/"graft",garments,options);
                }
                if (groom) {
                    // New topology and fitted clothes need fresh attachments.
                    // Keep the previous revision alive until every stage succeeds.
                    fs::rename(work/"graft",work/"ungroomed");
                    hair::stage_body(work/"ungroomed/studio.naneasset.json",work/"graft",groom);
                }
                tailoring::retain_clips(s.imported_->root/path(s.imported_->model),work/"graft/studio.naneasset.json");
                preview_import(s,work/"graft/studio.naneasset.json",true);
                s.gnm_edit_dir_=std::move(workspace);
                imported_head_dirty=true;
                s.mark_package_dirty();
                if (request.contains("portrait") || request.contains("restore")) s.focus_camera_face();
                notice=has_portrait ? "GNM Head and Body updated. Save to keep this shape." :
                    "GNM Body preview updated. Save to keep this shape.";
            } else {
                const auto out=unique_folder(dev.assets().parent_path(),dev.assets()/"characters",slug,&dev);
                const auto dest=out/(out.filename().wstring()+L".naneasset.json");
                bool published=false;
                try {
                    for (const auto& item : fs::directory_iterator(generated.parent_path())) {
                        if (item.path()==generated) continue;
                        if (!fs::is_regular_file(item.symlink_status()))
                            throw std::runtime_error("Unexpected GNM Body output.");
                        fs::copy_file(item.path(),out/item.path().filename());
                    }
                    fs::copy_file(executable_directory().value()/"character_studio/LICENSES/GOOGLE_GNM.txt",
                                  out/"GOOGLE_GNM.txt");
                    write(out/(out.filename().wstring()+L".studio.json"),{{"name",field(request,"name",slug)}});
                    fs::copy_file(generated,dest);
                    std::string error;
                    if (binary_store(s.project_directory_)) {
                        auto profile=read(out/(out.filename().wstring()+L".studio.json"));
                        publish_imported_model(dev.assets(),dest,Json::object(),profile,&dev);
                        published=true;
                    }
                    if (!s.load_character_file(dev.logical(dest),tool,error)) throw std::runtime_error(error);
                } catch (...) {
                    if (published) throw;
                    std::error_code ec;
                    fs::remove_all(out,ec);
                    if (ec) throw std::runtime_error("Could not clear incomplete body at "+utf8(out)+": "+ec.message());
                    throw;
                }
                notice="Created "+utf8(out.filename())+" / GNM Body";
            }
        } else if (action=="fit_target") {
            if (!same || !s.imported_ || s.package_dirty_ || request.at("revision")!=s.package_revision_ ||
                active_model(s.character_path_)!=path(field(request,"target")) ||
                !wardrobe_target_current(dev.assets(),dev.local(s.character_path_),request.at("link")) ||
                !wardrobe_source_current(dev.assets(),request.at("link")))
                throw std::runtime_error("The source or target changed during fitting. Compare them again.");
            transfer_report=result;
            fold_poses=request.value("fold_poses",Json::array());
            if (request.at("inspect")==true) {
                notice="Bind and garment checks finished. No changes were applied.";
                return;
            }
            preview_import(s,work/"graft/studio.naneasset.json");
            imported_head_dirty=true;
            s.gnm_edit_dir_=std::move(workspace);
            s.mark_package_dirty();
            notice="Preview the wardrobe on the target animations. Save to publish this revision.";
        } else if (action == "face_setup") {
            check_face_models();
            if (!(body_ready && glr_ready && gmr_ready)) throw std::runtime_error("Incomplete face model installation.");
            notice = "GNM, GLR Small and GMR verified";
        } else if (action == "face_head" || action == "face_identity") {
            if (!same || request.at("revision") != s.package_revision_ || request.contains("body") != s.imported_.has_value())
                throw std::runtime_error("The character changed during fitting. Your edits were kept.");
            if (s.imported_) {
                if (request.contains("wardrobe_preview"))
                    carry_wardrobe_preview(path(field(request,"body")),work/"graft/studio.naneasset.json",
                                           request.at("wardrobe_preview"));
                preview_import(s, work/"graft/studio.naneasset.json");
                imported_head_dirty = true;
                s.mark_package_dirty();
            } else install_head(s, work/"portrait", action == "face_identity");
            s.gnm_edit_dir_ = std::move(workspace);
            notice = "GNM head updated. Save the character to keep it.";
        } else if (action == "install") {
            config[model_key] = field(result,"model_path");
            detect();
            remember();
            notice = "Model verified";
        } else if (action == "blend") {
            if (file(work/"rigs.json")) {
                rigs = read(work/"rigs.json").get<std::vector<std::string>>();
                notice = "Select the armature to import";
                return;
            }
            const auto label = field(request,"rig").empty() ? utf8(blend.stem()) : field(request,"rig");
            if (refreshing) {
                if (!same || s.package_dirty_) throw std::runtime_error("Reopen the model before updating.");
                if (profile_path.empty()) throw std::runtime_error("Open the editable Studio source before updating.");
                const auto folder = unique_folder(dev.assets().parent_path(),
                    profile_path.parent_path()/"_studio_versions"/s.character_path_.stem().stem(),"revision");
                for (const auto& f : fs::directory_iterator(work/"model"))
                    if (f.is_regular_file()) fs::copy_file(f.path(),folder/f.path().filename());
                auto profile = source;
                if (!profile["history"].is_array()) profile["history"]=Json::array();
                profile["history"].push_back(field(profile,"active"));
                profile["rig"]=field(read(folder/"source.json"),"rig");
                activate(s,tool,folder/"body.naneasset.json",profile);
                return;
            }
            const auto out = unique_folder(dev.assets().parent_path(),dev.assets()/"characters",label,&dev);
            const auto dest = out/(out.filename().wstring()+L".naneasset.json");
            if (inside(s.project_directory_,blend)) {
                auto link=read(work/"model/source.json");
                link["blend"]=utf8(blend.lexically_relative(s.project_directory_));
                write(work/"model/source.json",link);
            }
            for (const auto& f : fs::directory_iterator(work/"model")) {
                if (f.is_regular_file() && f.path().filename() != "body.naneasset.json")
                    fs::copy_file(f.path(),out/f.path().filename());
            }
            fs::copy_file(work/"model/body.naneasset.json",dest);
            if (dev.workspace) {
                auto profile=read(out/"source.json");
                publish_imported_model(dev.assets(),dest,Json::object(),profile,&dev);
            }
            s.refresh_project_characters();
            s.request_open(dev.logical(dest),tool);
            page = StudioPanel::animations;
            notice = "Imported " + label + " / SOMA-30";
        } else if (!same) {
            throw std::runtime_error("The character changed. Select the take again.");
        } else if (action=="export_soma") {
            const auto out=unique_folder(s.project_directory_,directory,"soma_"+field(request,"name"));
            fs::copy_file(work/"motion.npz",out/"motion.npz");
            last_soma=out/"motion.npz";
            notice="Saved "+utf8(last_soma.lexically_relative(s.project_directory_));
        } else if (action == "export") {
            const auto out = unique_folder(s.project_directory_,directory,"cascadeur_"+field(request,"name"));
            fs::copy_file(work/"edit.fbx",out/"edit.fbx");
            fs::copy_file(work/"edit.blend",out/"edit.blend");
            fs::copy_file(work/"rest.json",out/"rest.json");
            write(out/"settings.json",request);
            last_export = out/"edit.fbx";
            exchanges.push_back(last_export);
            notice = "Saved " + utf8(last_export.lexically_relative(s.project_directory_));
            if (request["open"] == true) {
                start(s,{{"action","open_scene"},{"source",utf8(last_export)}});
                return;
            }
        } else if (action == "open_scene") {
            notice = "Opened " + field(result,"scene");
        } else {
            const auto take_file = work/"take.naneanim";
            auto name = field(request,"name");
            const bool capture=action=="gemx";
            const bool edit=capture && request.value("edit",true);
            if (capture) {
                if (request.at("revision")!=s.package_revision_)
                    throw std::runtime_error("Character changed during capture. Your edits were kept.");
                if (!result.value("soma77",false) || !file(work/"source.npz") || !file(work/"soma77.f32") ||
                    field(result,"soma_contacts").size()!=result.at("capture").at("frames").get<std::size_t>())
                    throw std::runtime_error("Incomplete GEM-X SOMA take.");
                capture_report=result.at("capture");
                check_capture_models();
                auto metadata=capture_report;
                metadata.erase("home");
                metadata.erase("fallback");
                request["capture"]=std::move(metadata);
                request.erase("revision");
                request.erase("edit");
            }
            if(action=="npz" || action=="generate" || capture) {
                auto& settings=action=="npz" ? request["settings"] : request;
                if (!settings.is_object()) settings=Json::object();
                if(result.contains("soma_contacts")) settings["soma_contacts"]=result.at("soma_contacts");
                if(result.value("soma77",false)) settings["soma77"]=true;
            }
            if (capture || action == "generate" || action == "return" || action == "pull" || action == "face_video") {
                if (action == "face_video") {
                    AnimationClip checked;
                    std::string error;
                    if (!read_face_take(take_file, checked, error) || !bind_face_take(s.active_skeleton(), checked, error))
                        throw std::runtime_error(error);
                    request["tracking"] = result;
                } else static_cast<void>(load_take(take_file,s.active_skeleton()));
                const auto fbx = action=="return" ? path(field(request,"source")) :
                                 action=="pull" ? work/"edited.fbx" : Path{};
                request.erase("model_path");
                request.erase("source");
                if (binary_project) {
                    takes.insert(takes.begin(),publish_take(dev,directory,name,std::move(request),[&](const Path& out) {
                        if (file(work/"source.npz"))
                            archive_motion_source(work/"source.npz",out/"source.npz.studio.json");
                        if (!fbx.empty()) archive_motion_source(fbx,out/"edited.fbx.studio.json");
                        if (result.value("soma77",false)) {
                            const auto frames=soma::read_detail(work/"soma77.f32");
                            write(out/"soma77.studio.json",{{"xyzw_f32le_hex",soma::encode_detail_hex(frames)}});
                        }
                        fs::copy_file(take_file,out/"take.naneanim");
                    }));
                } else {
                    const auto out = unique_folder(s.project_directory_,directory,name);
                    if (file(work/"source.npz")) fs::copy_file(work/"source.npz",out/"source.npz");
                    if (result.value("soma77",false)) fs::copy_file(work/"soma77.f32",out/"soma77.f32");
                    if (!fbx.empty()) fs::copy_file(fbx,out/"edited.fbx");
                    write(out/"settings.json",request);
                    fs::copy_file(take_file,out/"take.naneanim");
                    const auto label = "Saved / " + utf8(out.filename());
                    takes.insert(takes.begin(),Take{label,{{"action","file"},{"source",utf8(out/"take.naneanim")},{"settings",request}}});
                }
                select(s,takes.front());
                if (capture) {
                    if (!last_error.empty()) throw std::runtime_error(last_error);
                    if (edit) s.soma_command({{"action","unbake"}});
                    name+=" / GEM-X " + field(capture_report,"device") + " / " +
                        capture_report.at("tracked").dump()+"/"+capture_report.at("frames").dump()+" tracked";
                    if (capture_report.contains("fallback")) name+=". "+field(capture_report,"fallback");
                }
                if (action == "face_video") {
                    if (!s.imported_ && s.package_.face_takes.size() < 64)
                        include_face_take(s, path(field(takes.front().job,"source")), true);
                    s.focus_camera_face();
                    name += "   " + result.at("samples").dump() + " samples, " + result.at("missed").dump() + " missed";
                }
            } else {
                request["action"]="file";
                request["source"]=utf8(take_file);
                select(s,{name,request});
            }
            notice = "Loaded " + name;
        }
        s.set_status(notice,EditorTone::success);
    } catch (const std::exception& e) {
        if (capture_job) check_capture_models();
        last_error=e.what();
        notice.clear();
        s.set_status(last_error,EditorTone::danger);
    }
}

namespace {
void save_profile(const Path& target,const Json& profile) {
    auto staging = target;
    staging += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    try {
        write(staging,profile);
        fs::rename(staging,target);
    } catch (...) {
        std::error_code ec;
        fs::remove(staging,ec);
        throw;
    }
}
Path blender_executable() {
    const auto selected = environment(L"BLENDER_EXE");
    if (!selected.empty()) return selected;
    Path latest;
    for (const auto& entry : fs::directory_iterator(environment(L"ProgramFiles")/"Blender Foundation")) {
        const auto exe = entry.path()/"blender.exe";
        if (file(exe) && exe > latest) latest = exe;
    }
    if (latest.empty()) throw std::runtime_error("Set BLENDER_EXE to your Blender installation.");
    return latest;
}
}

bool StudioMotion::has_clip(const CharacterStudioShell& s, const std::string& name) const {
    return !name.empty() && !name.starts_with("Preview / ") &&
        (std::ranges::find(takes,name,&Take::label) != takes.end() ||
         std::ranges::find(s.preview_clips_,name,&AnimationClip::name) != s.preview_clips_.end());
}

void StudioMotion::sync_selection(CharacterStudioShell& s) {
    // The timeline can be playing an embedded clip while another take is open
    // for editing. Drop the preview copy only when its editor selection goes.
    const bool clear = current.empty() || removed.contains(current);
    if (removed.contains(s.preview_clip()) || (clear && s.preview_clip().starts_with("Preview / "))) {
        s.set_preview_clip("");
        s.set_preview_paused(true);
        s.set_preview_time(0.f);
        s.motion_player_ = {};
    }
    if (!clear) return;
    auto& clips = s.preview_clips_;
    if (!clips.empty() && clips.back().name.starts_with("Preview / ")) clips.pop_back();
    if (!current.empty()) assign(title,"new_take");
    current.clear();
    original = {};
    soma_data={};
    info = Json::object();
}

void StudioMotion::set_removed(CharacterStudioShell& s, std::string name, bool remove) {
    try {
        if (process) throw std::runtime_error("Wait for the animation job or cancel it.");
        if (directory.empty() || !inside(s.project_directory_,directory))
            throw std::runtime_error("Open a character inside the project first.");
        if (remove && (!has_clip(s,name) || removed.contains(name)))
            throw std::runtime_error("Clip not found in the list.");
        if (!remove && !removed.contains(name)) throw std::runtime_error("Clip not found in Removed.");
        if (!remove && !has_clip(s,name)) throw std::runtime_error("Clip source unavailable. Check the project files and refresh.");

        const auto& project_root = s.project_directory_;
        const auto view = binary_project ? AssetVfs::open(project_root,true) : nullptr;
        auto next = removed_clips(project_root,directory,view);
        if (next != removed) throw std::runtime_error("Clip list changed on disk. Refresh the project first.");
        if (remove) next.insert(name);
        else next.erase(name);
        if (view) {
            const auto key = directory.lexically_relative(project_root)/"removed_clips.studio.json";
            std::string error;
            if (!store_document(project_root/"assets"/key,next,error)) throw std::runtime_error(error);
        } else {
            fs::create_directories(directory);
            save_profile(directory/"removed_clips.json",next);
        }
        removed.swap(next);

        if (remove) sync_selection(s);
        else clip_filter.fill(0);
        last_error.clear();
        notice = remove ? "Removed " + name + " from this list" : "Restored " + name;
        s.set_status(notice,EditorTone::success);
    } catch (const std::exception& e) {
        last_error = e.what();
        s.set_status(last_error,EditorTone::danger);
    }
}

bool StudioMotion::pending_import(const CharacterStudioShell& s) const {
    return s.imported_ && imported_head_dirty;
}

bool StudioMotion::saves_game_model(const CharacterStudioShell& s) const {
    return !s.imported_ || pending_import(s) ||
        (binary_project && !profile_path.empty() &&
         (!source.contains("publication") || !source.at("publication").contains("store_revision") ||
          !source.at("publication").contains("archive_version"))) ||
        (!s.package_.gnm_head.empty() && !profile_path.empty() && !field(source,"active").empty());
}

StudioMotion::Path StudioMotion::game_model(const CharacterStudioShell& s) const {
    if (has_body || binary_project) return s.character_path_;
    if (!pending_import(s) && source.contains("original_model")) return s.character_path_;
    return s.imported_->pose_path.parent_path()/"game.naneasset.json";
}

void StudioMotion::bind_imported_head(CharacterStudioShell& s, const Path& asset) {
    s.package_.gnm_head.clear();
    const auto meta = read(asset);
    has_body = false;
    if (meta.contains("gnm_body")) {
        try {
            auto saved = meta.at("gnm_body");
            if (!saved.contains("base_top")) saved["base_top"]=Body{}.base_top;
            if (!saved.contains("base_bottom")) saved["base_bottom"]=Body{}.base_bottom;
            body_edit = body = saved.get<Body>();
            has_body = true;
        } catch (const Json::exception&) {
            last_error = "Invalid GNM Body parameters. Shape editing is disabled.";
        }
    }
    if (meta.contains("studio_gnm") && meta["studio_gnm"] == true) {
        s.package_.gnm_head = asset.parent_path()/"portrait/head.naneasset.json";
        if (meta.contains("gnm_source") || asset == active_model(s.character_path_)) {
            const auto doc = dev.local(s.character_path_);
            auto base = path(field(meta,"gnm_source"));
            if (base.empty()) base = path(field(source,"original_model"));
            graft_base = base.empty() ? doc : doc.parent_path()/base;
            if (graft_base != doc && !inside(doc.parent_path()/"_studio_versions"/doc.stem().stem(),graft_base))
                graft_base.clear();
        }
    } else graft_base = asset;
    has_portrait=has_body && meta.contains("gnm_portrait");
    s.garment_tints_ = {};
    if (has_body && s.imported_ && meta.contains("studio_tailoring")) {
        try {
            const auto clothes = tailoring::load_gnm_outfit(asset,tailoring::Id(s.imported_->skeleton.bones.size()));
            for (const auto& item : clothes)
                s.garment_tints_.at(item.pattern.slot) = item.pattern.panels.at(0).fabric.color;
        } catch (const std::exception& e) {
            last_error = e.what();
        }
    }
    sync_identity(has_portrait ? asset : s.package_.gnm_head);
    refresh_publication(s);
}

void StudioMotion::preview_import(CharacterStudioShell& s, const Path& asset, bool reshape) {
    ImportedCharacter next;
    std::string error;
    if (!next.load(asset,error)) throw std::runtime_error(error);
    const auto& prior = *s.imported_;
    const auto count = prior.skeleton.bones.size() - prior.controls.size();
    // The imported clip library uses numeric indices as well as names. Never
    // swap a body out from underneath it if the source rig changed on disk.
    if (next.skeleton.bones.size() != count + next.controls.size() ||
        next.skeleton.root_motion_bone_index != prior.skeleton.root_motion_bone_index)
        throw std::runtime_error("The source skeleton changed. Reopen the character.");
    for (std::size_t i=0; i<count; ++i) {
        const auto& a = prior.skeleton.bones[i];
        const auto& b = next.skeleton.bones[i];
        if (a.name != b.name || a.parent_index != b.parent_index || (!reshape && (a.inverse_bind_matrix != b.inverse_bind_matrix ||
            a.local_bind_translation != b.local_bind_translation || a.local_bind_rotation != b.local_bind_rotation ||
            a.local_bind_scale != b.local_bind_scale)))
            throw std::runtime_error("Incompatible bind pose at " + a.name);
    }
    for (auto& c : next.controls) {
        auto it = std::ranges::find(prior.controls,c.name,&ImportedCharacter::Control::name);
        if (it != prior.controls.end()) { c.value=it->value; c.pinned=it->pinned; }
    }
    const auto t = s.preview_time_;
    const auto paused = s.preview_paused_;
    const auto target = s.orbit_target_;
    const float distance=s.orbit_distance_, azimuth=s.orbit_azimuth_, elevation=s.orbit_elevation_;
    const auto ratio=next.extent.y/prior.extent.y;
    const bool drop_face = next.controls.empty() && field(info,"action")=="face_video";
    next.clips.clear(); // The current document already owns the unmodified clips.
    s.imported_ = std::move(next);
    bind_imported_head(s, asset);
    if (drop_face) {
        if (!s.preview_clips_.empty() && s.preview_clips_.back().name.starts_with("Preview / "))
            s.preview_clips_.pop_back();
        current.clear();
        original = {};
        info = Json::object();
        s.set_preview_clip("");
    }
    s.rebuild_preview_assets();
    if (reshape && !current.empty()) update_preview(s);
    if (!drop_face) s.set_preview_time(t);
    s.preview_paused_ = paused || drop_face;
    if (reshape) {
        s.orbit_target_=target*ratio;
        s.orbit_distance_=distance*ratio;
        s.orbit_azimuth_=azimuth;
        s.orbit_elevation_=elevation;
        s.update_orbit_camera();
        return;
    }
    s.focus_camera_face();
    page = StudioPanel::face;
}

void StudioMotion::restore_import(CharacterStudioShell& s) {
    if (has_portrait) {
        if (profile_path.empty() || !start(s,{{"action","body"},{"params",body},{"restore",true},
                                               {"revision",s.package_revision_}}))
            throw std::runtime_error("Cannot restore the original Body head right now.");
        return;
    }
    if (!s.imported_ || s.package_.gnm_head.empty() || graft_base.empty())
        throw std::runtime_error("Open a character with a replaced head first.");
    // The preview may own an unpublished cut. Restoring just the head
    // must keep this outfit and its dependency checks through the next Save.
    CharacterStudioShell::ScopedTempPreviewDir restored;
    if (pending_import(s) && !s.gnm_edit_dir_.dir.empty()) {
        const auto staged=s.gnm_edit_dir_.dir/"graft";
        const auto meta=read(staged/"studio.naneasset.json");
        if (meta.contains("studio_transfer")) {
            std::string error;
            if (!restored.create("nane_motion",error)) throw std::runtime_error(error);
            stage_wardrobe_bind(staged/"base/studio.naneasset.json",restored.dir/"graft",meta.at("studio_transfer"));
        }
    }
    preview_import(s,restored.dir.empty()?graft_base:restored.dir/"graft/studio.naneasset.json");
    imported_head_dirty = !restored.dir.empty() || active_model(s.character_path_) != graft_base;
    s.gnm_edit_dir_=std::move(restored);
    s.mark_package_dirty();
    s.package_dirty_ = imported_head_dirty;
    last_error.clear();
    notice = imported_head_dirty ? "Original head restored. Save to keep this revision." : "Original head restored.";
}

bool StudioMotion::save_import(CharacterStudioShell& s, std::string& error) {
    if (building_head()) { error = "Wait for the GNM preview to finish."; return false; }
    Path folder;
    try {
        const auto doc = dev.local(s.character_path_);
        if (binary_project && profile_path.empty())
            throw std::runtime_error("This VFS model has no editable source. Restore its .nanestudio archive or use migrate_character_sources.py.");
        if (!saves_game_model(s)) {
            if (s.imported_->controls.empty()) { error = "No changes to save."; return false; }
            if (!s.imported_->save_pose(error)) return false;
            if (binary_project) dev.save(doc);
            return true;
        }
        const auto base = doc.parent_path();
        if (profile_path.empty() || active_model(doc) != (field(source,"active").empty() ?
                doc : base/path(field(source,"active"))))
            throw std::runtime_error("The active revision changed. Reopen the character.");
        auto profile = source;
        if (!pending_import(s)) {
            // An existing GNM revision may predate automatic game updates.
            if (!s.imported_->controls.empty() && !s.imported_->save_pose(error)) return false;
            publish_imported_model(dev.assets(),doc,source,profile,&dev);
            source = std::move(profile);
            bind_imported_head(s,active_model(doc));
            notice = "Saved pose and updated the game model. GNM remains editable.";
            return true;
        }
        if (!profile["history"].is_array()) profile["history"]=Json::array();
        profile["history"].push_back(field(profile,"active"));
        auto target = graft_base;
        ImportedCharacter saved;
        const auto temp = s.gnm_edit_dir_.dir/"graft";
        auto staged = s.gnm_edit_dir_.dir.empty()?Json::object():read(temp/"studio.naneasset.json");
        const bool transfer = staged.contains("studio_transfer");
        if (transfer && !wardrobe_source_current(dev.assets(),staged.at("studio_transfer")))
            throw std::runtime_error("The wardrobe source changed after fitting. Reopen and compare it again.");
        if (transfer) {
            auto& link=staged.at("studio_transfer");
            if (!wardrobe_target_current(dev.assets(),doc,link))
                throw std::runtime_error("Target dependencies changed after fitting. Reopen and compare again.");
            link.erase("pending_target");
        }
        const bool restoring_head = !transfer && !has_body && s.package_.gnm_head.empty();
        if (!restoring_head) {
            if (!s.imported_->save_pose(error)) return false;
            folder = unique_folder(dev.assets().parent_path(),base/"_studio_versions"/doc.stem().stem(),"gnm");
            for (const auto& entry : fs::recursive_directory_iterator(temp)) {
                const auto out = folder/entry.path().lexically_relative(temp);
                if ((GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                    throw std::runtime_error("Unexpected link in GNM revision.");
                if (entry.is_directory()) fs::create_directory(out);
                else if (entry.is_regular_file()) fs::copy_file(entry.path(),out);
                else throw std::runtime_error("Unexpected file in GNM revision.");
            }
            const auto license = executable_directory().value()/"character_studio/LICENSES/GOOGLE_GNM.txt";
            if (has_body || !s.package_.gnm_head.empty()) fs::copy_file(license,folder/"GOOGLE_GNM.txt");
            if (!s.package_.gnm_head.empty()) fs::copy_file(license,folder/"portrait/GOOGLE_GNM.txt");
            target = folder/"studio.naneasset.json";
            if (transfer && !staged.value("studio_gnm",false)) write(target,staged);
            if (staged.value("studio_gnm",false)) {
                auto meta = staged;
                const auto intact = transfer ? folder/"base/studio.naneasset.json" : graft_base;
                meta["gnm_source"] = intact == doc ? "" : utf8(intact.lexically_relative(base));
                if (transfer) {
                    // Restoring the original head later activates this file
                    // directly. It needs the identical, committed wardrobe link.
                    auto bind=read(intact);
                    bind["studio_transfer"]=meta.at("studio_transfer");
                    write(intact,bind);
                } else if (publication.contains("link"))
                    meta["studio_transfer"]=publication.at("link");
                write(target,meta);
            }
            if (!saved.load(target,error)) throw std::runtime_error(error);
        }
        profile["active"] = target == doc ? "" : utf8(target.lexically_relative(base));
        publish_imported_model(dev.assets(),doc,source,profile,&dev);
        folder.clear(); // Published. The new revision now owns its files.
        source = std::move(profile);
        if (!restoring_head) {
            s.imported_->root = std::move(saved.root);
            s.imported_->asset_mount = std::move(saved.asset_mount);
            s.imported_->model = std::move(saved.model);
            s.imported_->pose_path = std::move(saved.pose_path);
            bind_imported_head(s,target);
            s.rebuild_preview_assets();
            if (!has_body || page==StudioPanel::face) s.focus_camera_face();
            s.gnm_edit_dir_.reset();
        }
        imported_head_dirty = false;
        notice = transfer ? "Saved the fitted wardrobe, target rig and editable source link." :
            restoring_head ? "Restored the original head in Studio and in the game." :
            "Saved editable GNM revision and updated the game model.";
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        if (!folder.empty()) {
            std::error_code ec;
            fs::remove_all(folder,ec);
            if (ec) error += " Cleanup failed for " + utf8(folder) + " " + ec.message();
        }
        return false;
    }
}

StudioMotion::Path StudioMotion::active_model(const Path& logical) const {
    const auto document=dev.local(logical);
    if (dev.workspace && document==logical && inside(dev.project/"assets",logical)) return logical;
    const auto folder = document.parent_path();
    const auto profile = read(folder / (document.stem().stem().wstring()+L".studio.json"));
    const auto active = field(profile,"active");
    if (!active.empty()) {
        const auto p = folder/path(active);
        if (inside(folder/"_studio_versions"/document.stem().stem(),p) && file(p)) return p;
    }
    return document;
}

void StudioMotion::activate(CharacterStudioShell& s,ICharacterStudioTool& tool,const Path& target,Json profile) {
    const auto document = dev.local(s.character_path_);
    const auto folder = document.parent_path();
    if (target != document && !inside(folder/"_studio_versions"/document.stem().stem(),target))
        throw std::runtime_error("Invalid revision path.");
    std::string error;
    ImportedCharacter checked;
    if (!checked.load(target,error)) throw std::runtime_error(error);
    const auto previous = source;
    const auto clip = current;
    auto motion = original;
    const auto settings = info;
    const auto t = s.preview_time_;
    const auto paused = s.preview_paused_;
    const auto was_page = page;
    profile["active"] = target == document ? "" : utf8(target.lexically_relative(folder));
    const bool update_game = binary_project || previous.contains("original_model") || read(target).value("studio_gnm",false);
    if (update_game) publish_imported_model(dev.assets(),document,previous,profile,&dev);
    else save_profile(profile_path,profile);
    if (!s.load_character_file(dev.logical(document),tool,error)) {
        if (update_game) {
            auto rollback = previous;
            publish_imported_model(dev.assets(),document,profile,rollback,&dev);
        } else save_profile(profile_path,previous);
        throw std::runtime_error(error);
    }
    // Keep unsaved trims and the exact playhead even for lazily decoded takes.
    bool compatible=!motion.tracks.empty();
    for (auto& track : motion.tracks) {
        track.bone_index=s.active_skeleton().find_bone_index(track.bone_name);
        if (track.bone_index<0) compatible=false;
    }
    if (compatible) {
        current=clip;
        original=std::move(motion);
        info=settings;
        update_preview(s);
        s.set_preview_time(t);
        s.preview_paused_=paused;
    } else if (const auto i=std::ranges::find(takes,clip,&Take::label); i!=takes.end()) {
        select(s,*i);
    }
    page=was_page;
    last_error.clear();
    s.set_status("Loaded character revision. Original mesh and takes preserved.",EditorTone::success);
}

void StudioMotion::refresh_blend(CharacterStudioShell& s) {
    const auto src = s.project_directory_/path(field(source,"blend"));
    if (profile_path.empty() || !file(src) || lower(utf8(src.extension()))!=".blend")
        throw std::runtime_error("Link a saved .blend file first.");
    start(s,{{"action","blend"},{"source",utf8(src)},{"rig",field(source,"rig")},
             {"keep_uv",source.contains("keep_uv") && source["keep_uv"]==true},{"update",true}});
}

void StudioMotion::undo_blend(CharacterStudioShell& s,ICharacterStudioTool& tool) {
    auto next = source;
    auto& history = next["history"];
    if (!history.is_array() || history.empty()) throw std::runtime_error("No earlier Blender revision.");
    const auto previous=history.back().get<std::string>();
    history.erase(history.end()-1);
    const auto doc=dev.local(s.character_path_);
    activate(s,tool,previous.empty() ? doc : doc.parent_path()/path(previous),next);
}

void StudioMotion::refresh_publication(const CharacterStudioShell& s) {
    publication=profile_path.empty()?Json::object():
        imported_publication_state(dev.assets(),dev.local(s.character_path_),source);
    if (binary_project && !profile_path.empty()) {
        publication["target"]=utf8(s.character_path_);
        publication["archive"]=utf8(dev.archive(s.character_path_));
        try {
            if (publication.contains("store_revision") && publication.at("store_revision")!=
                binary_package_revision(*AssetVfs::open(dev.project,true),content_name(s.character_path_.lexically_relative(dev.project/"assets"))))
                publication["status"]="changed";
        } catch (const std::exception& e) {
            publication["status"]="unavailable";
            publication["error"]=e.what();
        }
    }
}

namespace {
Json transfer_job(DevCharacters& dev,const Path& document,const Path& active,
                  const Path& uncut,Json options) {
    if (dev.workspace) {
        const auto link=read(active).value("studio_transfer",Json::object());
        auto src=path(field(options,"source",field(link,"source")));
        if (src.extension()==".nanestudio")
            src=Path("characters")/src.stem()/(src.stem().wstring()+L".naneasset.json");
        if (!src.empty()) {
            const auto local=dev.open((dev.project/"assets"/src).lexically_normal());
            if (!inside(dev.assets(),local)) throw std::runtime_error("Select an editable .nanestudio wardrobe archive.");
            options["source"]=utf8(local);
        }
        const auto reference=path(field(options,"reference"));
        if (reference.is_absolute() && inside(dev.project/"assets",reference))
            options["reference"]=utf8(reference.lexically_relative(dev.project/"assets"));
    }
    return wardrobe_transfer_request(dev.assets(),dev.local(document),active,uncut,options);
}
} // namespace

bool StudioMotion::fit_target(CharacterStudioShell& s,const Json& options) {
    if (process || s.package_dirty_ || pending_import(s))
        throw std::runtime_error("Save or discard the current edits before fitting a wardrobe.");
    if (!s.imported_ || has_body || profile_path.empty())
        throw std::runtime_error("Open the editable target rig first. Dev V2 needs its .nanestudio archive.");
    const auto active=s.imported_->root/path(s.imported_->model);
    auto request=transfer_job(dev,s.character_path_,active,graft_base,options);
    request["revision"]=s.package_revision_;
    transfer_report=Json::object();
    return start(s,std::move(request));
}

void StudioMotion::transfer_panel(CharacterStudioShell& s,ICharacterStudioTool& tool) {
    if (!ImGui::CollapsingHeader("Game model")) return;
    if (ImGui::SmallButton("Check version")) refresh_publication(s);
    ImGui::SameLine();
    ImGui::TextDisabled("%s",field(publication,"status").c_str());
    ImGui::TextWrapped("%s",field(publication,"target").c_str());
    if (const auto active=field(publication,"revision");!active.empty()) {
        ImGui::TextWrapped("Revision   %s",active.c_str());
        ImGui::TextDisabled("%s",field(publication,"at_utc","No export date").c_str());
    }
    if (publication.contains("error")) ImGui::TextWrapped("%s",field(publication,"error").c_str());
    if (has_body) return;
    if (publication.contains("link")) {
        const auto& link=publication.at("link");
        ImGui::TextWrapped("Wardrobe   %s",field(link,"source").c_str());
        ImGui::TextDisabled("%s",publication.value("source_current",false)?
                            "Source revision is current":"Source changed or missing");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",field(link,"revision").c_str());
    }
    ImGui::BeginDisabled(process || s.package_dirty_);
    const bool undo=source.contains("history") && !source["history"].empty() && ImGui::Button("Undo saved revision");
    ImGui::SeparatorText("Wardrobe from another rig");
    if (ImGui::Button("Choose source...")) {
        auto p=pick(s.window_.handle,L"Saved character\0*.naneasset.json;*.nanestudio\0",
                    s.project_directory_/(dev.workspace?"art/studio/characters":"assets"));
        if (!p.empty()) {
            transfer_source=p;
            transfer_reference.clear();
            transfer_report.clear();
            transfer_sections.clear();
            target_sections.clear();
        }
    }
    if (!transfer_source.empty()) ImGui::TextWrapped("%s",utf8(transfer_source.filename()).c_str());
    if (ImGui::Checkbox("Fit to bones",&fit_by_bones)) transfer_report.clear();
    ImGui::SetItemTooltip("Map each joint along its own chain. Check the fit before saving. The game rig keeps its own palette.");
    if (!fit_by_bones) {
        ImGui::TextWrapped("Use a matching fitted cut as a reference. Only changes since the reference move the cloth.");
        if (ImGui::Button("Source reference...")) {
            auto p=pick(s.window_.handle,L"Source revision\0*.naneasset.json\0",
                        transfer_source.empty()?s.project_directory_/"assets":transfer_source.parent_path());
            if (!p.empty()) {
                transfer_reference=p;
                transfer_report.clear();
            }
        }
        ImGui::SetItemTooltip("Choose the saved cut that matches the target. The first link defaults to the current source.");
        if (!transfer_reference.empty()) ImGui::TextWrapped("%s",utf8(transfer_reference).c_str());
        if (ImGui::Checkbox(fold_poses.empty()?"Keep target weights":"Start with target weights",&keep_target_weights))
            transfer_report.clear();
    }
    if (ImGui::Checkbox("Use source materials",&source_materials)) transfer_report.clear();
    if (ImGui::TreeNode("Fit folds to poses")) {
        ImGui::TextWrapped("Optional. Add target animation frames to refine cloth weights. Remove all frames to skip this step.");
        const auto& bones=s.active_skeleton().bones;
        const bool pose_ready=!s.bind_pose_override_ && s.preview_pose_.bone_count==bones.size() &&
            std::ranges::find(s.preview_clips_,s.preview_clip_name_,&AnimationClip::name)!=s.preview_clips_.end();
        ImGui::BeginDisabled(!pose_ready || fold_poses.size()>=8);
        if (ImGui::SmallButton("Add current pose")) {
            Json skin=Json::object();
            for (std::size_t i=0;i<bones.size();++i) {
                if (bones[i].name.starts_with("morph:")) continue;
                const auto& matrix=s.preview_pose_.skin_matrices[i];
                auto& values=skin[bones[i].name];
                for (int row=0;row<3;++row)
                    for (int col=0;col<4;++col) values.push_back(matrix[col][row]);
            }
            const auto label=s.preview_clip_name_+" / "+std::to_string(std::lround(s.preview_time_*1000.F))+" ms";
            if (std::ranges::none_of(fold_poses,[&](const Json& item){return item.contains("skin") && item.at("skin")==skin;})) {
                fold_poses.push_back({{"label",label},{"skin",std::move(skin)}});
                transfer_report.clear();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("%zu / 8",fold_poses.size());
        if (!pose_ready) ImGui::TextWrapped("Select a target clip and pause at a difficult fold.");
        for (auto i=fold_poses.begin();i!=fold_poses.end();) {
            ImGui::PushID(static_cast<int>(i-fold_poses.begin()));
            const bool remove=ImGui::SmallButton("Remove");
            ImGui::SameLine();
            ImGui::TextWrapped("%s",field(*i,"label","Invalid sample").c_str());
            ImGui::PopID();
            if (remove) {i=fold_poses.erase(i);transfer_report.clear();}
            else ++i;
        }
        ImGui::TreePop();
    }
    ImGui::BeginDisabled(transfer_source.empty() && !publication.contains("link"));
    const bool choose=ImGui::Button(transfer_sections.empty()?"Choose sections...":"Reload sections");
    ImGui::SetItemTooltip("Map source meshes to the target. Unchecked sections, including hands and footwear, stay on the target.");
    if (!transfer_sections.empty() && ImGui::TreeNode("Mesh sections")) {
        for (auto& row:transfer_sections) {
            ImGui::PushID(row.source.c_str());
            if (ImGui::Checkbox(row.source.c_str(),&row.selected)) transfer_report.clear();
            if (row.selected) {
                ImGui::SetNextItemWidth(-1);
                const auto label=fit_by_bones?"Match or add":"Match fitted cut";
                if (ImGui::BeginCombo("##section",row.target.empty()?label:row.target.c_str())) {
                    if (ImGui::Selectable(label,row.target.empty())) {row.target.clear();transfer_report.clear();}
                    for (const auto& name:target_sections)
                        if (ImGui::Selectable(name.c_str(),row.target==name)) {row.target=name;transfer_report.clear();}
                    ImGui::EndCombo();
                }
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    ImGui::BeginDisabled(!transfer_sections.empty() && std::ranges::none_of(transfer_sections,&MeshChoice::selected));
    const bool compare=ImGui::Button("Compare rigs");
    ImGui::SameLine();
    const bool preview=ImGui::Button("Preview fit");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    // Complete all ImGui scopes before doing I/O or reporting invalid input.
    if (undo) {undo_blend(s,tool);return;}
    if (choose || compare || preview) {
        Json options={{"mode",fit_by_bones?"bones":"calibrated"},{"inspect",compare},
                      {"source_materials",source_materials},{"keep_weights",keep_target_weights},{"fold_poses",fold_poses}};
        if (!transfer_source.empty()) options["source"]=utf8(transfer_source);
        if (!transfer_reference.empty()) options["reference"]=utf8(transfer_reference);
        if (choose) {
            options["mode"]="bones"; // Listing does not require a calibration.
            const auto active=s.imported_->root/path(s.imported_->model);
            const auto job=transfer_job(dev,s.character_path_,active,graft_base,options);
            const auto src=read(path(field(job,"source"))),dst=read(active);
            const auto& mapping=job.at("sections");
            const auto& sections=dst.at("submeshes");
            const auto protected_count=dst.value("studio_gnm",false)?5u:0u;
            if (sections.size()<protected_count || sections.size()>512 || src.at("submeshes").size()>512)
                throw std::runtime_error("Invalid number of mesh sections.");
            target_sections.clear();
            for (std::size_t i=0;i<sections.size()-protected_count;++i)
                target_sections.push_back(field(sections.at(i),"name"));
            transfer_sections.clear();
            for (const auto& row:src.at("submeshes")) {
                const auto name=field(row,"name");
                transfer_sections.push_back({name,field(mapping,name.c_str()),mapping.empty()?name.starts_with("cloth_"):mapping.contains(name)});
            }
            transfer_report.clear();
        } else {
            for (const auto& row:transfer_sections) if (row.selected)
                options["sections"][row.source]=row.target.empty()?Json(nullptr):Json(row.target);
            (void)fit_target(s,options);
        }
    }
    if (!transfer_report.contains("joints")) return;
    const auto& r=transfer_report;
    ImGui::Text("Bones   %d to %d    /    %d shared",r.value("source_bones",0),r.value("target_bones",0),r.value("common",0));
    ImGui::Text("Changed   %d parents   %d local   %d bind",r.value("changed_parents",0),
                r.value("changed_locals",0),r.value("changed_inverse",0));
    if (ImGui::TreeNode("Bind differences")) {
        for (auto& j:r.at("joints")) {
            ImGui::TextWrapped("%s   local %.5g   inverse %.5g",field(j,"name").c_str(),j.value("local",0.),j.value("inverse_bind",0.));
            if (j.at("source_parent")!=j.at("target_parent"))
                ImGui::TextWrapped("%s to %s",field(j,"source_parent").c_str(),field(j,"target_parent").c_str());
        }
        for (auto key:{"source_only","target_only"}) {
            ImGui::TextDisabled("%s",key==std::string_view("source_only")?"Source only":"Target only");
            for (const auto& name:r.at(key)) ImGui::TextWrapped("%s",name.get_ref<const std::string&>().c_str());
        }
        ImGui::TreePop();
    }
    for (const auto& row:r.at("sections")) {
        ImGui::TextWrapped("%s to %s",field(row,"source").c_str(),field(row,"target").c_str());
        ImGui::TextDisabled("Seam %.3f mm   /   edge %.1f mm",row.value("seam_mm",0.),row.value("longest_edge_mm",0.));
        ImGui::TextDisabled("Across center %d   /   side swaps %d",row.value("center_crossings",0),row.value("side_swaps",0));
        if (row.contains("fold_fit")) {
            const auto& stats=row.at("fold_fit");
            ImGui::TextWrapped("%s",field(stats,"status").c_str());
            ImGui::Text("Adjusted points   %d",stats.value("adjusted",0));
            if (ImGui::TreeNode(row.at("source").get_ref<const std::string&>().c_str(),"Pose checks")) {
                for (const auto& pose:stats.at("poses")) {
                    ImGui::TextWrapped("%s",field(pose,"label").c_str());
                    const auto& a=pose.at("before");
                    const auto& b=pose.at("after");
                    ImGui::Text("Outside flips   %d to %d",a.value("outer",0),b.value("outer",0));
                    ImGui::Text("Lining flips    %d to %d",a.value("lining",0),b.value("lining",0));
                    ImGui::Text("Edge   %.1f to %.1f mm",a.value("edge_mm",0.),b.value("edge_mm",0.));
                    ImGui::Text("Stretch   %.2fx to %.2fx",a.value("peak",0.),b.value("peak",0.));
                    if (a.contains("contacts") && b.contains("contacts")) {
                        const auto& old=a.at("contacts");
                        const auto& next=b.at("contacts");
                        ImGui::TextDisabled("Other mesh crossings");
                        ImGui::Text("Outside   %d to %d",old.value("outer",0),next.value("outer",0));
                        ImGui::Text("Lining    %d to %d",old.value("lining",0),next.value("lining",0));
                        ImGui::Text("Rim       %d to %d",old.value("rim",0),next.value("rim",0));
                        if (old.contains("self_pairs") && next.contains("self_pairs")) {
                            const auto& start=old.at("self_pairs");
                            const auto& end=next.at("self_pairs");
                            static constexpr const char* labels[]={"Outer/outer","Outer/lining","Outer/rim",
                                                                  "Lining/lining","Lining/rim","Rim/rim"};
                            if (start.size()==std::size(labels) && end.size()==std::size(labels)) {
                                ImGui::TextDisabled("Self-intersection pairs");
                                for (std::size_t i=0;i<std::size(labels);++i)
                                    ImGui::Text("%s   %d to %d",labels[i],start.at(i).get<int>(),end.at(i).get<int>());
                            }
                        }
                    }
                }
                ImGui::TextWrapped("Flips measure local shell orientation. Inspect contacts on the actual animation.");
                ImGui::TreePop();
            }
        }
    }
    ImGui::TextWrapped("Only bind geometry and weights transfer. Preview target animations before saving.");
}

void StudioMotion::blender_panel(CharacterStudioShell& s,ICharacterStudioTool& tool) {
    try {
        transfer_panel(s,tool);
        const auto linked = field(source,"blend");
        const auto src = s.project_directory_/path(linked);
        if (has_body) {
            ImGui::TextDisabled("GNM Body   /   SOMA-30");
            if (source.contains("history") && !source["history"].empty()) {
                ImGui::BeginDisabled(s.package_dirty_);
                if (ImGui::SmallButton("Undo saved shape")) undo_blend(s,tool);
                ImGui::EndDisabled();
            }
        } else if (linked.empty()) {
            ImGui::TextDisabled("No Blender source linked");
        } else {
            ImGui::TextWrapped("%s",utf8(src.filename()).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",utf8(src).c_str());
            if (ImGui::Button("Blender")) {
                if (lower(utf8(src.extension()))!=".blend" || !file(src)) throw std::runtime_error("Relink the .blend source.");
                open_external(blender_executable(),src);
            }
            ImGui::SameLine();
            if (ImGui::Button("Update")) {
                if (s.package_dirty_) throw std::runtime_error("Save the current pose first.");
                refresh_blend(s);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Refresh from the saved .blend file");
            if (source.contains("history") && !source["history"].empty()) {
                if (ImGui::Button("Undo update")) {
                    if (s.package_dirty_) throw std::runtime_error("Save the current pose first.");
                    undo_blend(s,tool);
                }
            }
        }
        if (!has_body && ImGui::SmallButton(linked.empty() ? "Link .blend..." : "Relink...")) {
            auto p=pick(s.window_.handle,L"Blender character\0*.blend\0",s.project_directory_);
            if (!p.empty()) {
                auto profile=source;
                profile["blend"]=utf8(inside(s.project_directory_,p) ? p.lexically_relative(s.project_directory_) : p);
                profile.erase("rig");
                profile.erase("keep_uv");
                save_profile(profile_path,profile);
                if (binary_project) dev.save(dev.local(s.character_path_));
                source=std::move(profile);
            }
        }
        if (ImGui::CollapsingHeader("Identity")) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##label",display_name.data(),display_name.size());
            if (ImGui::Button("Save name") && display_name[0]) {
                auto profile=source;
                profile["name"]=display_name.data();
                save_profile(profile_path,profile);
                if (binary_project) dev.save(dev.local(s.character_path_));
                source=std::move(profile);
                s.package_.identity.display_name=display_name.data();
                s.refresh_project_characters();
                s.update_window_title();
            }
        }
        ImGui::Separator();
    } catch (const std::exception& e) { last_error=e.what(); }
}

CharacterTrashEntry StudioMotion::active_entry(const CharacterStudioShell& s) const {
    const auto& root = s.project_directory_;
    const auto doc = fs::absolute(s.character_path_).lexically_normal();
    const auto folder = doc.parent_path();
    // Opening a cooked Studio model without its original package redirects
    // to its source snapshot. Hide the model that the browser discovered.
    if (!s.imported_ && folder.filename() == "source" &&
        folder.parent_path().parent_path() == root/"assets/characters" &&
        folder.parent_path().filename() == doc.stem().stem()) {
        const auto cooked = folder.parent_path()/(folder.parent_path().filename().wstring()+L".naneasset.json");
        return {cooked.lexically_relative(root),true};
    }
    const bool generated = !binary_project && has_body && folder.parent_path() == root/"assets/characters" &&
        folder.filename() == doc.stem().stem() && file(folder/"GOOGLE_GNM.txt");
    return {doc.lexically_relative(root),s.imported_.has_value() && !generated};
}

void StudioMotion::change_trash(CharacterStudioShell& s, ICharacterStudioTool& tool,
                                CharacterTrashEntry entry, bool restore) {
    if (process || s.package_dirty_) throw std::runtime_error("Finish the current job and save changes first.");
    if (restore) {
        if (std::ranges::find(trash,entry) == trash.end()) throw std::runtime_error("Character not found in Trash.");
    } else if (s.character_path_.empty() || entry != active_entry(s)) {
        throw std::runtime_error("The selected character changed. Select it again.");
    }
    change_character_trash(s.project_directory_,entry,restore);
    const bool switch_document = !restore || s.character_path_.empty();
    if (!restore) s.character_path_.clear();
    s.refresh_project_characters();
    filter.fill(0);
    std::string error;
    if (restore) {
        if (s.character_path_.empty() && !s.load_character_file(s.project_directory_/entry.document,tool,error)) {
            s.set_status("Restored. Open failed: "+error,EditorTone::warning);
            return;
        }
    } else {
        if (!s.project_characters_.empty()) {
            const auto next = s.project_characters_.front().path;
            static_cast<void>(s.load_character_file(next,tool,error));
        }
        if (s.character_path_.empty()) {
            // No saved document is selected. Never save a placeholder over the
            // last character or attach its motion library to a new character.
            s.apply_new_character(make_default_character_package("new_character","New Character"),{},tool);
            s.package_dirty_ = false;
            s.update_window_title();
        }
    }
    // A package attaches its takes when its preview is installed. Complete
    // the switch before another command can edit the old motion directory.
    if (switch_document && !s.imported_ && s.preview_rebuild_requested_) {
        s.rebuild_preview_assets();
        s.preview_rebuild_requested_ = false;
        if (!s.preview_error_.empty()) return;
    }
    if (!error.empty()) {
        s.set_status("Moved to Trash. Next character could not open: "+error,EditorTone::warning);
        return;
    }
    notice = (restore ? "Restored " : "Moved to Trash: ") + utf8(entry.document.filename());
    s.set_status(notice,EditorTone::success);
}

void StudioMotion::library(CharacterStudioShell& s, ICharacterStudioTool& tool) {
    ImGui::TextWrapped("%s",project.c_str());
    ImGui::TextDisabled("%zu characters",s.project_characters_.size());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##character-filter","Find a character", filter.data(), filter.size());
    ImGui::BeginDisabled(process != nullptr);
    if (ImGui::Button("+ New")) {
        assign(s.new_char_name_buf_,"New Character");
        assign(s.new_char_slug_buf_,"new_character");
        if (s.package_dirty_) {
            s.pending_unsaved_action_ = CharacterStudioShell::PendingUnsavedAction::create_new;
            s.open_unsaved_modal_ = true;
        } else s.open_new_char_modal_ = true;
    }
    if (ImGui::GetContentRegionAvail().x >= 158.f) ImGui::SameLine();
    if (ImGui::Button("Import .blend")) {
        auto p = pick(s.window_.handle,L"Human Generator\0*.blend\0",s.project_directory_);
        if (!p.empty()) start(s,{{"action","blend"},{"source",utf8(p)}});
    }
    ImGui::BeginDisabled(s.package_dirty_);
    ImGui::BeginDisabled(s.character_path_.empty());
    if (ImGui::Button("Delete...")) {
        pending_delete = active_entry(s);
        ImGui::OpenPopup("Delete character?");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s",s.package_dirty_ ? "Save changes before deleting." : "Delete the selected character");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(trash.empty());
    if (ImGui::Button("Trash")) ImGui::OpenPopup("Character trash");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    const auto commit = [&](CharacterTrashEntry entry, bool restore) {
        try { change_trash(s,tool,std::move(entry),restore); }
        catch (const std::exception& e) { s.set_status(e.what(),EditorTone::danger); }
        ImGui::CloseCurrentPopup();
    };
    ImGui::SetNextWindowSize(ImVec2(440,0),ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Delete character?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s",s.package_.identity.display_name.c_str());
        ImGui::TextWrapped("%s",utf8(pending_delete.document).c_str());
        ImGui::Separator();
        ImGui::TextWrapped("%s",pending_delete.hidden ?
            "Remove this model from the Studio list? The game files will stay in place." :
            ImportedCharacter::accepts(pending_delete.document) ?
            "Move this GNM model to Trash? Game references will stop working until you restore it." :
            "Move the editable character to Trash? Published game files will stay in place.");
        ImGui::TextWrapped("Animations and materials are kept. You can restore this character from Trash.");
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button("Move to Trash")) commit(pending_delete,false);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("Character trash")) {
        ImGui::TextDisabled("Select a character to restore");
        ImGui::Separator();
        for (const auto& entry : trash) {
            if (ImGui::Selectable(utf8(entry.document).c_str(),false,ImGuiSelectableFlags_NoAutoClosePopups)) {
                commit(entry,true);
                break;
            }
        }
        ImGui::EndPopup();
    }
    if (s.imported_ && !profile_path.empty()) blender_panel(s,tool);
    if (!reference_scenes.empty()) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##project_scenes","Cascadeur scenes...")) {
            for (const auto& p : reference_scenes)
                if (ImGui::Selectable(utf8(p.filename()).c_str()))
                    start(s,{{"action","open_scene"},{"source",utf8(p)}});
            ImGui::EndCombo();
        }
    }
    if (!rigs.empty()) {
        ImGui::TextWrapped("Choose a character in %s",utf8(blend.filename()).c_str());
        for (const auto& name : rigs) {
            if (ImGui::Button(name.c_str())) {
                start(s,{{"action","blend"},{"source",utf8(blend)},{"rig",name},{"update",refreshing}});
                break;
            }
        }
    }
    if (ImGui::BeginChild("##roster",ImVec2(0,0))) {
        const auto query = lower(filter.data());
        int id=0;
        for (const auto& e : s.project_characters_) {
            if (!query.empty() && !lower(e.label).contains(query)) continue;
            ImGui::PushID(id++);
            const bool active = e.path == s.character_path_;
            const auto chosen = ImGui::Selectable(e.label.c_str(),active);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",utf8(e.path).c_str());
            ImGui::PopID();
            if (chosen && !active) {
                const auto target = e.path;
                s.request_open(target,tool);
                break;
            }
        }
    }
    ImGui::EndChild();
    ImGui::EndDisabled();
}

bool StudioMotion::building_head() const noexcept {
    return process && process->head;
}

bool StudioMotion::generating() const noexcept {
    return process && process->generation;
}

void StudioMotion::draw_generation(CharacterStudioShell& s) {
    if (!generating()) return;
    const auto& job = process->request;
    const auto elapsed = process->elapsed_seconds();
    const auto seconds = static_cast<long long>(elapsed);
    ImGui::TextColored({.47f,.86f,.95f,1.f},"Kimodo  /  %s  /  %s",
        job.at("model")=="seed" ? "SEED" : "RP",job.at("version").get_ref<const std::string&>().c_str());
    ImGui::TextWrapped("%s",notice.c_str());
    char label[64]{};
    std::snprintf(label,sizeof label,"Generating   %02lld:%02lld",seconds/60,seconds%60);
    // The C API returns a complete take without step callbacks. Negative
    // fractions animate ImGui's indeterminate bar without inventing a percentage.
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram,ImVec4{.10f,.44f,.55f,1.f});
    ImGui::ProgressBar(-1.f-static_cast<float>(std::fmod(elapsed*.65,1.0)),{-1.f,ImGui::GetFrameHeight()+6.f},label);
    ImGui::PopStyleColor();
    ImGui::TextDisabled("%d frames   /   %d steps   /   seed %d",job.at("frames").get<int>(),
        job.at("steps").get<int>(),job.at("seed").get<int>());
    if (ImGui::Button("Cancel generation")) {
        stop();
        s.motion_dir_.reset();
        notice.clear();
        s.set_status("Generation cancelled.",EditorTone::info);
        return;
    }
    ImGui::TextWrapped("%s",job.at("prompt").get_ref<const std::string&>().c_str());
}

void StudioMotion::capture_panel(CharacterStudioShell& s, bool soma_rig) {
    if (!ImGui::CollapsingHeader("Motion Capture / GEM-X")) return;
    ImGui::PushID("gemx");
    constexpr const char* modes[]={"auto","cpu","directml","cuda"};
    ImGui::TextWrapped("One person, full body in view. Process a local video at 30 fps.");
    ImGui::Combo("Backend",&capture_backend,"Auto\0CPU\0DirectML\0CUDA\0");
    const std::string choice=modes[capture_backend];
    const auto mode=capture_device(choice);
    const bool available=mode=="cpu" || (mode=="cuda" ? capture_cuda>=0 : capture_dml>=0);
    const auto label=mode=="cpu" ? std::string("CPU") : mode=="cuda" ? capture_cuda_label :
        capture_dxgi_label+" / DirectML";
    if (available) {
        ImGui::TextWrapped("%s",label.c_str());
        if (capture_ready.value(mode,false)) ImGui::TextDisabled("Installed for this user");
        else ImGui::TextWrapped("First use installs the models and runtime (about 8 GB of models).");
        if (mode=="directml") ImGui::TextDisabled("DirectML cache uses another 6.3 GiB.");
    } else ImGui::TextWrapped("Device unavailable. Choose Auto or CPU.");
    ImGui::BeginDisabled(!available);
    if (ImGui::Button("Install / verify GEM-X",{-1,0}))
        start(s,{{"action","gemx_setup"},{"backend",choice}});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",utf8(capture_home()).c_str());
    if (!capture_report.empty() && !process) {
        ImGui::TextWrapped("Last run on %s, %.1f s",field(capture_report,"device").c_str(),
            capture_report.value("seconds",0.0));
        if (capture_report.contains("fallback")) ImGui::TextWrapped("%s",field(capture_report,"fallback").c_str());
    }
    ImGui::Separator();
    ImGui::BeginDisabled(!soma_rig);
    if (ImGui::Button("Choose video...",{-1,0})) {
        const auto input=pick(s.window_.handle,L"Video\0*.mp4;*.mov;*.m4v;*.avi;*.mkv;*.webm\0",
                              capture_video.empty() ? s.project_directory_ : capture_video.parent_path());
        if (!input.empty()) {
            capture_video=input;
            const auto stem=utf8(input.stem());
            assign(capture_name,stem.size()<capture_name.size() ? stem : "capture");
            capture_start=capture_duration=0.f;
        }
    }
    if (!capture_video.empty()) {
        ImGui::TextWrapped("%s",utf8(capture_video.filename()).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",utf8(capture_video).c_str());
    }
    ImGui::InputText("Take",capture_name.data(),capture_name.size());
    ImGui::InputFloat("Start (s)",&capture_start,0.f,0.f,"%.3f");
    ImGui::InputFloat("Length (s)",&capture_duration,0.f,0.f,"%.3f");
    ImGui::TextDisabled("0 = remaining video, up to 60 s");
    ImGui::Checkbox("Estimate camera rotation",&capture_rotation);
    ImGui::Checkbox("Open in SOMA editor",&capture_edit);
    ImGui::BeginDisabled(capture_video.empty());
    if (ImGui::Button(capture_edit ? "Capture & edit" : "Capture & play",{-1,0}))
        start(s,{{"action","gemx"},{"backend",choice},{"name",capture_name.data()},
                 {"start",capture_start},{"duration",capture_duration},{"source",utf8(capture_video)},
                 {"camera",capture_rotation ? "background" : "static"},{"edit",capture_edit}});
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::Separator();
}

void StudioMotion::animations(CharacterStudioShell& s) {
    ImGui::BeginDisabled(process != nullptr);
    const bool soma_rig=soma::supported(s.active_skeleton());
    if (soma_rig) {
        if (ImGui::Button("New SOMA animation...")) ImGui::OpenPopup("Create animation");
        if (ImGui::BeginPopup("Create animation")) {
            ImGui::InputInt("Frames",&new_frames);
            ImGui::InputInt("FPS",&new_rate);
            if (ImGui::Button("Start from bind pose")) {
                try {
                    s.soma_command({{"action","new"},{"frames",new_frames},{"fps",new_rate}});
                    ImGui::CloseCurrentPopup();
                } catch (const std::exception& e) { last_error=e.what(); }
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        const bool resume=field(info,"action")=="soma_layers";
        ImGui::BeginDisabled(current.empty() || field(info,"action")=="face_video");
        ImGui::PushStyleColor(ImGuiCol_Button,studio::accent);
        if (ImGui::Button(resume ? "Open layers" : "Unbake & edit",{-1,0})) {
            try { s.soma_command({{"action",resume ? "open" : "unbake"}}); }
            catch (const std::exception& e) { last_error=e.what(); }
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::Separator();
    } else ImGui::TextDisabled("SOMA editor requires a SOMA-30 rig.");
    capture_panel(s,soma_rig);
    if (ImGui::Checkbox("Kimodo",&enabled)) remember();
    if (enabled) {
        ImGui::SameLine();
        ImGui::TextColored(ready ? ImVec4{.44f,.82f,.6f,1} : ImVec4{.97f,.69f,.3f,1},
            "%s   %s",native ? "NVIDIA" : "kimodo.cpp",ready ? "Ready" : "Setup");
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::SetNextItemWidth(w*.39f);
        bool change = ImGui::Combo("##backend",&backend,"Auto\0kimodo.cpp\0NVIDIA\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w*.25f);
        change |= ImGui::Combo("##model",&model,"RP\0SEED\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        change |= ImGui::Combo("##version",&version,versions,native ? (model ? 2 : 3) : 1);
        if (change) { detect(); remember(); }
        if (ImGui::CollapsingHeader("Model location & download", ready ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextWrapped("%s",device.c_str());
            if (native && gpu<0) ImGui::TextWrapped("CUDA GPU with at least 17 GiB required. Select Auto to use kimodo.cpp.");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##location",model_path.data(),model_path.size());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",model_path.data());
            if (ImGui::IsItemDeactivatedAfterEdit()) { check_model(); remember(); }
            if (ImGui::Button("Browse...")) {
                const auto p = pick(s.window_.handle,native ? L"NVIDIA checkpoint\0config.yaml\0" :
                    L"Kimodo model\0*.gguf\0",path(model_path.data()).parent_path());
                if (!p.empty()) {
                    assign(model_path,utf8(native ? p.parent_path() : p));
                    remember();
                    detect();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Download")) start(s,generation("install"));
            ImGui::SameLine();
            if (ImGui::Button("Detect")) { config.erase(model_key); detect(); remember(); }
            ImGui::TextWrapped("%s",native ?
                "Requires CUDA and Hugging Face access to Meta Llama 3. Uses HF_TOKEN or the local login." :
                "RP or SEED 1.1 GB + shared encoder 8.2 GB. Existing files are verified.");
        }
        ImGui::InputTextMultiline("##prompt",prompt.data(),prompt.size(),{-1,54});
        if (!prompt[0] && !ImGui::IsItemActive()) {
            auto pos=ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddText({pos.x+7,pos.y+6},ImGui::GetColorU32(ImGuiCol_TextDisabled),
                "Describe the motion...");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Describe the motion, e.g. A person waves with their right hand.");
        ImGui::SetNextItemWidth(w*.17f);
        ImGui::DragInt("Frames",&frames,1,30,300);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w*.14f);
        ImGui::DragInt("Steps",&steps,1,1,200);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w*.21f);
        ImGui::DragInt("Seed",&seed,1,0,2147483646);
        ImGui::SetNextItemWidth(w*.46f);
        ImGui::InputTextWithHint("##newtake","Take name",title.data(),title.size());
        ImGui::SameLine();
        const char* hint = generation_hint();
        ImGui::BeginDisabled(hint != nullptr);
        if (!hint) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.10f,.36f,.45f,1.f});
        if (ImGui::Button("Generate & play",{-1,0}) && start(s,generation("generate"))) ImGui::SetScrollY(0.f);
        if (!hint) ImGui::PopStyleColor();
        ImGui::EndDisabled();
        if (hint) ImGui::TextWrapped("%s",hint);
        else if (!ready && model_error!=last_error) ImGui::TextWrapped("%s",model_error.c_str());
    }
    ImGui::Separator();
    if (ImGui::Button("Import take...")) {
        const auto p = pick(s.window_.handle,L"Animations\0*.npz;*.naneanim;*.fbx\0",s.project_directory_);
        if (!p.empty()) {
            const auto ext = lower(utf8(p.extension()));
            const auto label = utf8(p.stem());
            if (ext == ".fbx") start(s,{{"action","return"},{"name",label},{"source",utf8(p)}});
            else select(s,{label,{{"action",ext == ".npz" ? "npz" : "file"},{"source",utf8(p)},{"name",label}}});
        }
    }
    if (soma_rig) {
        ImGui::SameLine();
        ImGui::BeginDisabled(current.empty() || field(info,"action")=="face_video");
        if (ImGui::Button("Export SOMA NPZ")) start(s,{{"action","export_soma"},{"name",current}});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("SOMA-30/77 rotations with root travel and foot contacts.");
        ImGui::EndDisabled();
        if (!last_soma.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Open folder##soma")) {
                try { open_external(last_soma.parent_path()); }
                catch (const std::exception& e) { last_error=e.what(); }
            }
        }
    }
    const bool external=!soma_rig || ImGui::CollapsingHeader("FBX / Cascadeur");
    if (external) {
        if (ImGui::Button("Export FBX")) start(s,{{"action","export"},{"name",s.preview_clip()},{"open",false}});
        ImGui::SameLine();
        if (ImGui::Button("Cascadeur")) start(s,{{"action","export"},{"name",s.preview_clip()},{"open",true}});
    }
    if (external && !last_export.empty()) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##exchange",utf8(last_export.parent_path().filename()).c_str())) {
            for (const auto& f : exchanges)
                if (ImGui::Selectable(utf8(f.parent_path().filename()).c_str(),f==last_export)) last_export=f;
            ImGui::EndCombo();
        }
        if (ImGui::Button("Folder")) {
            try { open_external(last_export.parent_path()); } catch (const std::exception& e) { last_error = e.what(); }
        }
        ImGui::SameLine();
        if (ImGui::Button("Reopen")) {
            start(s,{{"action","open_scene"},{"source",utf8(last_export)}});
        }
        ImGui::SameLine();
        if (ImGui::Button("Pull edits"))
            start(s,{{"action","pull"},{"name",std::string(title.data())+"_casc"},{"source",utf8(last_export)}});
        ImGui::SameLine();
        if (ImGui::Button("FBX...")) {
            const auto p = pick(s.window_.handle,L"Cascadeur animation\0*.fbx\0",last_export.parent_path());
            if (!p.empty()) start(s,{{"action","return"},{"source",utf8(p)},{"name",utf8(p.stem())+"_edit"}});
        }
    }
    ImGui::EndDisabled();
}

void StudioMotion::properties(CharacterStudioShell& s) {
    ImGui::BeginDisabled(process != nullptr);
    char archive[48]{};
    std::snprintf(archive,sizeof archive,"Removed (%zu)",removed.size());
    const float archive_width = ImGui::CalcTextSize(archive).x + ImGui::GetStyle().FramePadding.x*2.f;
    ImGui::SetNextItemWidth(removed.empty() ? -1.f : -archive_width-ImGui::GetStyle().ItemSpacing.x);
    ImGui::InputTextWithHint("##take-filter","Find a clip",clip_filter.data(),clip_filter.size());
    if (!removed.empty()) {
        ImGui::SameLine();
        if (ImGui::Button(archive)) ImGui::OpenPopup("##removed");
        ImGui::SetNextWindowSizeConstraints({190,0},{480,320});
        if (ImGui::BeginPopup("##removed")) {
            ImGui::TextDisabled("Select a clip to restore");
            ImGui::Separator();
            std::string restore;
            for (const auto& name : removed) {
                if (ImGui::Selectable(name.c_str())) restore=name;
            }
            ImGui::EndPopup();
            if (!restore.empty()) set_removed(s,std::move(restore),false);
        }
    }
    const auto query = lower(clip_filter.data());
    std::string remove;
    if (ImGui::BeginChild("##takes",{0,std::max(88.f,ImGui::GetContentRegionAvail().y*.44f)},ImGuiChildFlags_Borders)) {
        const auto display = [&](const std::string& name) {
            if (removed.contains(name) || (!query.empty() && !lower(name).contains(query))) return false;
            const bool selected = ImGui::Selectable(name.c_str(),current == name);
            if (ImGui::BeginPopupContextItem()) {
                ImGui::TextDisabled("%s",name.c_str());
                if (ImGui::MenuItem("Remove from list")) remove=name;
                ImGui::EndPopup();
            }
            return selected;
        };
        for (const auto& clip : s.preview_clips_) {
            if (!clip.name.starts_with("Preview / ") && display(clip.name)) {
                select(s,{clip.name,{{"action","embedded"}}});
                break;
            }
        }
        for (const auto& take : takes) {
            if (display(take.label)) { select(s,take); break; }
        }
    }
    ImGui::EndChild();
    if (!remove.empty()) set_removed(s,std::move(remove),true);
    if (has_clip(s,current)) {
        if (ImGui::SmallButton("Remove")) set_removed(s,current,true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove from this character's list. Restore anytime from Removed.");
        if (!current.empty()) ImGui::SameLine();
    }
    if (!current.empty() && !original.tracks.empty()) {
        ImGui::TextWrapped("%s   %.2f s   %.1f fps",current.c_str(),original.duration_seconds,original.ticks_per_second);
        if (has_body && field(info,"action")!="face_video") {
            const auto layer=info.find("face_layer");
            const auto* label=layer!=info.end() && layer->is_string() ?
                layer->get_ref<const std::string&>().c_str() : "Layer face video...";
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##face-layer",label)) {
                bool available=false;
                for (const auto& take : takes) {
                    if (removed.contains(take.label) || !take.job.contains("settings") ||
                        field(take.job.at("settings"),"action")!="face_video") continue;
                    available=true;
                    if (ImGui::Selectable(take.label.c_str())) layer_face(s,take.label);
                }
                if (!available) ImGui::TextDisabled("Import a video in Face first.");
                ImGui::EndCombo();
            }
        }
        bool changed = ImGui::Checkbox("Loop",&loop);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("In place",&in_place);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-55);
        changed |= ImGui::SliderFloat("Speed",&speed,.1f,3.f,"%.2fx",ImGuiSliderFlags_AlwaysClamp);
        const float gap = std::min(.001f,original.duration_seconds);
        ImGui::SetNextItemWidth(-55);
        changed |= ImGui::SliderFloat("Start",&first,0.f,last-gap,"%.3f s",ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(-55);
        changed |= ImGui::SliderFloat("End",&last,first+gap,original.duration_seconds,"%.3f s",ImGuiSliderFlags_AlwaysClamp);
        if (changed) update_preview(s);
        ImGui::SetNextItemWidth(-125);
        ImGui::InputText("##name",title.data(),title.size());
        ImGui::SameLine();
        if (ImGui::Button("Save as copy",{-1,0})) save_copy(s);
        if (field(info,"action")=="soma_layers" && ImGui::Button("Unbake trimmed copy",{-1,0})) {
            try { s.soma_command({{"action","unbake"}}); }
            catch (const std::exception& e) { last_error=e.what(); }
        }
        if (field(info, "action") == "face_video") {
            auto i = std::ranges::find(takes, current, &Take::label);
            if (!s.imported_ && i != takes.end()) {
                const auto file_path = path(field(i->job, "source"));
                bool included = std::ranges::find(s.package_.face_takes, file_path) != s.package_.face_takes.end();
                if (ImGui::Checkbox("Include in Cook & Verify", &included)) include_face_take(s, file_path, included);
            }
            if (info.contains("tracking") && info["tracking"].is_object()) {
                const auto& stats = info.at("tracking");
                if (stats.contains("samples") && stats.contains("missed") && stats.at("samples").is_number_unsigned()
                    && stats.at("missed").is_number_unsigned())
                    ImGui::TextDisabled("Source   %u samples, %u missed",stats.at("samples").get<unsigned>(),stats.at("missed").get<unsigned>());
            }
        }
        if (info.contains("prompt")) {
            ImGui::TextWrapped("%s %s  /  %s  /  %s frames, %s steps, seed %s",
                field(info,"model","rp").c_str(),field(info,"version","v1.1").c_str(),
                field(info,"backend","kimodo.cpp").c_str(),info["frames"].dump().c_str(),
                info["steps"].dump().c_str(),info["seed"].dump().c_str());
            if (ImGui::Button("Reuse prompt and settings")) {
                assign(prompt,field(info,"prompt"));
                model = field(info,"model") == "seed";
                if (field(info,"backend")=="nvidia" && gpu>=0) backend=2;
                if (field(info,"backend")=="cpp") backend=1;
                version = field(info,"version")=="v1" ? 1 : field(info,"version")=="v1.2" ? 2 : 0;
                for (auto [key,value] : {std::pair{"frames",&frames},{"steps",&steps},{"seed",&seed}})
                    if (info[key].is_number_integer()) *value = info[key].get<int>();
                detect();
            }
            ImGui::TextWrapped("%s",field(info,"prompt").c_str());
        }
    } else ImGui::TextWrapped("Select a clip to edit it. Right-click a clip to remove it from the list.");
    ImGui::EndDisabled();
}

StudioMotion::Json StudioMotion::summary(const CharacterStudioShell& s) const {
    Json labels = Json::array();
    const auto hint = generation_hint();
    for (auto& clip : s.preview_clips_)
        if (!clip.name.starts_with("Preview / ") && !removed.contains(clip.name)) labels.push_back(clip.name);
    for (auto& item : takes) if (!removed.contains(item.label)) labels.push_back(item.label);
    return {{"clips",labels},{"removed_clips",removed},{"selected",current},{"playing",!s.preview_paused_},{"time",s.preview_time_},
        {"busy",bool(process)},{"generating",generating()},{"soma_output",utf8(last_soma)},
        {"soma_joints",soma::supported(s.active_skeleton())?(soma_data.rotations.empty()?30:77):0},
        {"soma_contacts",soma_data.contacts.size()},
        {"gemx",{{"auto",capture_device("auto")},{"directml",capture_dxgi_label},{"cuda",capture_cuda_label},
                 {"busy",capturing()},{"elapsed",capturing() ? process->elapsed_seconds() : 0.0},
                 {"home",utf8(capture_home())},{"ready",capture_ready},{"last",capture_report},
                 {"selected",info.value("capture",Json::object())},{"editing",bool(s.soma_)}}},
        {"face_models",{{"gnm",gnm_ready},{"gnm_body",body_ready},{"gmr",gmr_ready},{"glr_small",glr_ready}}},
        {"gnm_body",has_body ? Json(body) : Json(nullptr)},{"document",utf8(s.character_path_)},
        {"gnm_portrait",has_portrait},
        {"gnm_identity",{{"editable",(!has_body || has_portrait) && editable_identity},{"seed",applied_identity.seed},
                        {"blend",applied_identity.blend},{"adjustments",applied_identity.adjustments}}},
        {"face_tracking",field(info,"action")=="face_video" && info.contains("tracking") ? info.at("tracking") : Json::object()},
        {"face_takes",s.package_.face_takes.size()},
        {"generation_seconds",generating() ? process->elapsed_seconds() : 0.0},
        {"error",last_error},{"notice",notice},{"output",utf8(last_export)},
        {"publication",publication},{"transfer",transfer_report},
        {"source",source},{"asset",binary_project ? utf8(s.character_path_.lexically_relative(dev.project/"assets")) : s.preview_model_rel_},
        {"generate_enabled",enabled && !hint},
        {"generation_hint",hint ? hint : ""},
        {"device",device},{"ready",ready},{"model_error",model_error},{"kimodo",generation("generate")},{"layout",s.four_views_ ? 4 : 1},
        {"instances",s.renderer_.skinning_active_node_count()},{"rigs",rigs},{"directory",utf8(directory)}};
}
} // namespace nane
