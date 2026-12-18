#include "character_studio_application.hpp"

#include "character_performance.hpp"
#include <string_view>
#include <exception>
#include <iostream>

int main(int argc, char** argv) {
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
