#include "dev_character_store.hpp"
#include "runtime_assets.hpp"
#include "scene_uuid.hpp"
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace nane {
namespace {
namespace fs = std::filesystem;
using Path = fs::path;
struct Close {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void,Close>;

std::string utf8(const Path& path) {
    const auto value=path.generic_u8string();
    return {value.begin(),value.end()};
}

bool below(const Path& root, const Path& path) {
    return StudioAssetPublication::valid_relative_path(path.lexically_relative(root));
}

void lock_source(StudioAssetPublication& writer,const Path& project,const Path& rel) {
    std::string error;
    if (!writer.begin(project,rel,error)) throw std::runtime_error(error);
}

bool character_entry(const Path& rel) {
    return StudioAssetPublication::valid_relative_path(rel) &&
           rel.parent_path().parent_path()=="characters" &&
           rel.parent_path().filename()==rel.stem().stem() &&
           rel.filename().wstring().ends_with(L".naneasset.json");
}

Path pending_file(const Path& source,const std::string& revision) {
    return Path(source.wstring()+L".pending-"+std::wstring(revision.begin(),revision.end()));
}

void check_source(const Path& project,const Path& source) {
    const auto rel=source.lexically_relative(project);
    if (!StudioAssetPublication::valid_relative_path(rel) || _wcsicmp(rel.begin()->c_str(),L"assets")==0)
        throw std::runtime_error("Keep editable Dev V2 sources in the project outside assets/.");
    auto dir=project;
    for (const auto& part:rel) {
        dir/=part;
        const auto attrs=GetFileAttributesW(dir.c_str());
        if (attrs==INVALID_FILE_ATTRIBUTES) {
            const auto err=GetLastError();
            if (err==ERROR_FILE_NOT_FOUND || err==ERROR_PATH_NOT_FOUND) return;
            throw std::runtime_error("Cannot inspect Studio source "+utf8(dir));
        }
        if (attrs&FILE_ATTRIBUTE_REPARSE_POINT)
            throw std::runtime_error("Cannot publish through a linked Studio source path: "+utf8(dir));
    }
}
} // namespace

bool dev_asset_path(const Path& path) {
    auto p=fs::weakly_canonical(fs::absolute(path));
    for (;p!=p.root_path();p=p.parent_path())
        if (_wcsicmp(p.filename().c_str(),L"assets")==0 && binary_store(p.parent_path())) return true;
    return false;
}

StudioSourceWorkspace::StudioSourceWorkspace() {
    const auto dir=fs::temp_directory_path()/("ncs-"+format_scene_uuid(generate_scene_uuid()).substr(0,12));
    if (!fs::create_directory(dir)) throw std::runtime_error("Could not reserve a private Studio workspace.");
    root=dir;
}

StudioSourceWorkspace::~StudioSourceWorkspace() noexcept {
    std::error_code ec;
    fs::remove_all(root,ec);
    if (ec) std::fwprintf(stderr,L"Cannot remove private Studio workspace: %ls\n",root.c_str());
}

void StudioSourceWorkspace::archive(const Path& folder,const Path& file,bool unpack) const {
    const auto worker=executable_directory().value()/"character_studio/motion";
    const auto exe=worker/"python/python.exe";
    auto cmd=L"\""+exe.wstring()+L"\" -I -B -X utf8 \""+(worker/"character_archive.py").wstring()+L"\"";
    const auto diagnostic=root/"archive-error.txt";
    fs::remove(diagnostic);
    std::ofstream request(root/"archive-request.json",std::ios::binary);
    request << nlohmann::json{{"action",unpack?"unpack":"pack"},{"archive",utf8(file)},{"root",utf8(folder)}}.dump();
    request.close();
    if (!request) throw std::runtime_error("Cannot write the Studio archive request.");
    STARTUPINFOW startup{};
    startup.cb=sizeof startup;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,root.c_str(),&startup,&pi))
        throw std::runtime_error("Cannot run the Studio archive worker. Reinstall the Character Studio runtime.");
    Handle child(pi.hProcess),thread(pi.hThread);
    DWORD code{};
    if (WaitForSingleObject(child.get(),INFINITE)!=WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(),&code) || code) {
        std::ifstream input(diagnostic,std::ios::binary);
        std::string reason;
        std::getline(input,reason);
        throw std::runtime_error("Studio source archive failed: "+utf8(file)+" "+reason);
    }
}

ArchivedPortrait::ArchivedPortrait(const Path& archive):file(archive) {
    workspace.archive(head().parent_path(),file,true);
    if (!fs::is_regular_file(head())) throw std::runtime_error("Missing portrait in "+utf8(file));
}

void recover_dev_source(const Path& project,const Path& source,const std::string& entry) {
    check_source(project,source);
    if (!fs::is_directory(source.parent_path())) return;
    const auto prefix=source.filename().wstring()+L".pending-";
    for (const auto& item:fs::directory_iterator(source.parent_path())) {
        const auto name=item.path().filename().wstring();
        if (!name.starts_with(prefix)) continue;
        const auto revision=utf8(Path(name.substr(prefix.size())));
        if (!parse_scene_uuid(revision) || !fs::is_regular_file(item.symlink_status())) continue;
        if (binary_package_revision(*AssetVfs::open(project,true),entry)==revision)
            fs::rename(item.path(),source);
    }
}

void recover_dev_templates(const Path& project) {
    const auto directory=project/"characters";
    if (!binary_store(project) || !fs::is_directory(directory)) return;
    // A first save can leave only a pending recipe. Recover it before slug
    // lookup or project discovery can mistake the cooked model for an import.
    for (const auto& item:fs::directory_iterator(directory)) {
        const auto filename=item.path().filename().wstring();
        const auto pos=filename.rfind(L".pending-");
        if (pos==std::wstring::npos || !parse_scene_uuid(utf8(Path(filename.substr(pos+9))))) continue;
        const Path recipe=filename.substr(0,pos);
        if (!recipe.wstring().ends_with(L".nanechar.json")) continue;
        const auto slug=recipe.stem().stem();
        const auto entry=Path("characters")/slug/(slug.wstring()+L".naneasset.json");
        if (!character_entry(entry)) continue;
        StudioAssetPublication writer;
        lock_source(writer,project,entry);
        recover_dev_source(project,directory/recipe,content_name(entry));
    }
}

void publish_dev_source(const Path& project,const Path& source,const Path& staged,
                        const BinaryPackageUpdate& update,const Path& runtime) {
    check_source(project,source);
    const auto pending=pending_file(source,update.revision);
    fs::create_directories(source.parent_path());
    if (fs::exists(pending)) throw std::runtime_error("Pending Studio save exists. Reopen the character.");
    fs::rename(staged,pending);
    std::string error;
    if (!publish_binary_package(project,runtime,update,error)) {
        fs::remove(pending);
        throw std::runtime_error("Dev V2 publication failed for "+update.entry+": "+error+
            ". Reopen the current Studio source or choose an unused character name.");
    }
    // Never roll back an already switched catalog or discard its matching source.
    std::error_code ec;
    fs::rename(pending,source,ec);
    if (ec) std::fwprintf(stderr,L"Studio will recover the published source on reopen: %ls\n",pending.c_str());
}

void DevCharacters::initialize(const Path& directory) {
    project=directory;
    if (binary_store(directory)) workspace=std::make_unique<StudioSourceWorkspace>();
}

Path DevCharacters::assets() const {
    return workspace ? workspace->root/"assets" : project/"assets";
}

Path DevCharacters::local(const Path& name) const {
    if (workspace && below(project/"assets",name)) {
        const auto path=assets()/name.lexically_relative(project/"assets");
        if (opened.contains(archive(name)) && fs::is_regular_file(path)) return path;
    }
    return name;
}

Path DevCharacters::logical(const Path& document) const {
    return workspace && below(assets(),document) ? project/"assets"/document.lexically_relative(assets()) : document;
}

Path DevCharacters::archive(const Path& document) const {
    const auto rel=logical(document).lexically_relative(project/"assets");
    if (!workspace || !character_entry(rel)) return {};
    return project/"art/studio/characters"/(rel.stem().stem().wstring()+L".nanestudio");
}

Path DevCharacters::open(const Path& name) {
    if (!workspace) return name;
    const auto rel=name.lexically_relative(project/"assets");
    if (!below(project/"assets",name)) {
        if (dev_asset_path(name)) throw std::runtime_error("Open the model with --project pointing to its Dev V2 project.");
        return name;
    }
    const auto file=archive(name);
    if (fs::is_regular_file(name) || (!file.empty() && fs::is_directory(name.parent_path()) &&
                                    !fs::is_empty(name.parent_path())))
        throw std::runtime_error("Loose character in Dev V2 assets. Close Studio and run scripts/migrate_character_sources.py "
            "\""+utf8(project)+"\" \""+utf8(rel.stem().stem())+"\" --apply. Use new_character and save_character for new work.");
    if (file.empty()) return name;
    const auto dest=assets()/rel;
    StudioAssetPublication writer;
    lock_source(writer,project,rel);
    recover_dev_source(project,file,content_name(rel));
    if (!fs::is_regular_file(file)) {
        opened.erase(file);
        return name;
    }
    const auto stamp=fs::last_write_time(file);
    if (opened.contains(file) && opened.at(file)==stamp && fs::is_regular_file(dest)) return dest;
    // Extract into a new private folder. Never unpack over a live preview.
    const auto folder=workspace->root/format_scene_uuid(generate_scene_uuid()).substr(0,8);
    workspace->archive(folder,file,true);
    if (!fs::is_regular_file(folder/dest.filename())) throw std::runtime_error("Missing editable model in "+utf8(file));
    fs::create_directories(dest.parent_path().parent_path());
    if (fs::exists(dest.parent_path()))
        fs::rename(dest.parent_path(),workspace->root/format_scene_uuid(generate_scene_uuid()).substr(0,8));
    fs::rename(folder,dest.parent_path());
    opened[file]=stamp;
    return dest;
}

bool DevCharacters::taken(const Path& folder) const {
    if (!workspace) return false;
    const auto model=folder/(folder.filename().wstring()+L".naneasset.json");
    const auto rel=model.lexically_relative(assets());
    const auto view=binary_view(project/"assets");
    if (!view) throw std::runtime_error("Dev V2 store unavailable. Reopen the project.");
    return fs::exists(archive(model)) || fs::exists(logical(folder)) ||
           fs::exists(project/"characters"/(folder.filename().wstring()+L".nanechar.json")) ||
           view->lookup(content_name(rel));
}

void DevCharacters::save(const Path& document,const BinaryPackageUpdate* update,const Path& runtime) {
    const auto file=archive(document);
    if (!workspace || file.empty() || !below(assets(),document))
        throw std::runtime_error("Dev V2 requires a Studio source. Use new_character or migrate_character_sources.py.");
    const auto rel=document.lexically_relative(assets());
    StudioAssetPublication writer;
    lock_source(writer,project,rel);
    recover_dev_source(project,file,content_name(rel));
    if (fs::exists(file)!=opened.contains(file) || (opened.contains(file) && opened.at(file)!=fs::last_write_time(file)))
        throw std::runtime_error("Studio source changed. Reopen the character before saving.");
    const auto staged=writer.staging_root()/file.filename();
    workspace->archive(document.parent_path(),staged,false);
    if (update) publish_dev_source(project,file,staged,*update,runtime);
    else {
        fs::create_directories(file.parent_path());
        fs::rename(staged,file);
    }
    // A post-commit filesystem error must never trigger rollback of an
    // already published revision. A subsequent save requires reopening.
    std::error_code ec;
    const auto stamp=fs::last_write_time(file,ec);
    if (!ec) opened[file]=stamp;
}
} // namespace nane
