#pragma once
#include "binary_store.hpp"
#include "studio_asset_publication.hpp"
#include <map>

namespace nane {

// Zip operations run in the existing isolated Windows Studio Python runtime.
// The workspace outlives readers of the model (including the preview worker).
struct StudioSourceWorkspace final {
    using Path = std::filesystem::path;
    StudioSourceWorkspace();
    ~StudioSourceWorkspace() noexcept;
    StudioSourceWorkspace(const StudioSourceWorkspace&) = delete;
    StudioSourceWorkspace& operator=(const StudioSourceWorkspace&) = delete;
    Path root;
    void archive(const Path& folder, const Path& file, bool unpack) const;
};

struct ArchivedPortrait final {
    StudioSourceWorkspace workspace;
    std::filesystem::path file;
    explicit ArchivedPortrait(const std::filesystem::path& archive);
    std::filesystem::path head() const { return workspace.root/"portrait/head.naneasset.json"; }
};

struct DevCharacters final {
    using Path = std::filesystem::path;
    Path project;
    std::unique_ptr<StudioSourceWorkspace> workspace;
    std::map<Path,std::filesystem::file_time_type> opened;

    void initialize(const Path& directory);
    [[nodiscard]] Path assets() const;
    [[nodiscard]] Path local(const Path& logical) const;
    [[nodiscard]] Path logical(const Path& document) const;
    [[nodiscard]] Path archive(const Path& document) const;
    [[nodiscard]] Path open(const Path& logical);
    [[nodiscard]] bool taken(const Path& folder) const;
    void save(const Path& document, const BinaryPackageUpdate* update = nullptr,
              const Path& runtime = {});
};

// The catalog is the commit point. An interrupted save keeps the new source
// beside the old one until the matching VFS revision can be observed.
void recover_dev_source(const std::filesystem::path& project, const std::filesystem::path& source,
                        const std::string& entry);
void recover_dev_templates(const std::filesystem::path& project);
void publish_dev_source(const std::filesystem::path& project, const std::filesystem::path& source,
                        const std::filesystem::path& staged, const BinaryPackageUpdate& update,
                        const std::filesystem::path& runtime);
bool dev_asset_path(const std::filesystem::path& path);
} // namespace nane
