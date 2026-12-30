// Generates dummy assets from the command line:
//
//   generate [options] <folder with the Core UPKs> <output folder> <packages>...
//
//   --vertices <limit>    of each mesh: a number, 0, "box" (the default) or "all"
//   --texture <limit>     longest side: a number, 0 or "all". 128 by default
//   --caches <folder>     with the game's .tfc files, for larger textures

#include "Estimate.hpp"
#include "Generator.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    try {
        std::vector<std::string> arguments(argv + 1, argv + argc);
        dummyassets::Options options;
        while (arguments.size() > 1 && arguments[0].starts_with("--")) {
            const std::string name = arguments[0], value = arguments[1];
            arguments.erase(arguments.begin(), arguments.begin() + 2);
            const auto limit = [&] {
                return value == "all" ? dummyassets::UNLIMITED : value == "box" ? dummyassets::BOXES : std::stoi(value);
            };
            if (name == "--vertices") {
                options.maxVertices = limit();
            }
            else if (name == "--texture") {
                options.maxTexture = limit();
            }
            else if (name == "--caches") {
                options.textureCaches.push_back(value);
            }
        }
        if (arguments.size() < 3) {
            std::cerr << "generate [options] <folder with the Core UPKs> <output folder> <packages>...\n";
            return 2;
        }

        // Also UDK's compiled scripts, or those from scripts.py
        std::vector<std::filesystem::path> scripts;
        for (const auto& file : std::filesystem::directory_iterator(arguments[0])) {
            if (file.path().extension() == ".u" || dummyassets::isScriptPackage(dummyassets::Package::titleOf(file.path()))) {
                scripts.push_back(file.path());
            }
        }
        std::sort(scripts.begin(), scripts.end());
        dummyassets::Generator generator(scripts);
        for (const std::string& failure : generator.failures()) {
            std::cout << "Could not be read: " << failure << "\n";
        }

        int failed = 0;
        dummyassets::TextureCaches caches(options.textureCaches);
        for (std::size_t i = 2; i < arguments.size(); ++i) {
            try {
                std::uint64_t estimate = 0;
                try {
                    estimate = dummyassets::estimateSize(dummyassets::inspect(arguments[i]), options, caches);
                }
                catch (const dummyassets::PackageError& e) {
                    std::cout << "Cannot be inspected: " << e.what() << "\n";    // then it must not be possible to generate, either
                }
                const dummyassets::GeneratedPackage package = generator.generate(arguments[i], options);
                const std::string report = dummyassets::describe(package);
                const std::uint64_t size = package.data.size() + report.size();
                std::cout << report << "  Estimated: " << estimate << " for " << size << " bytes\n";
                if (estimate < size) {
                    std::cout << "  The estimate is too low\n";
                    ++failed;
                }
                if (!package.data.empty()) {
                    dummyassets::save(package, arguments[1]);
                }
            }
            catch (const std::exception& e) {
                std::cout << arguments[i] << ": " << e.what() << "\n";
                ++failed;
            }
        }
        return failed ? 1 : 0;
    }
    catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 2;
    }
}
