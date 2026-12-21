#include "character_studio_application.hpp"

#include "character_performance.hpp"
#include <string_view>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
int wmain(int argc, wchar_t** wide) {
    std::vector<std::string> args;
    std::vector<char*> pointers;
    args.reserve(argc);
    for (int i=0;i<argc;++i) {
        const auto bytes=std::filesystem::path(wide[i]).u8string();
        args.emplace_back(bytes.begin(),bytes.end());
        pointers.push_back(args.back().data());
    }
    pointers.push_back(nullptr);
    auto argv=pointers.data();
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--performance")
            return nane::run_character_performance(argc, argv);
        nane::CharacterStudioApplication app;
        return app.run(argc, argv);
    } catch (const std::exception& ex) {
        std::cerr << "nane_character_studio fatal error: " << ex.what() << '\n';
        return 1;
    }
}
