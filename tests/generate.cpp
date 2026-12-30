// Generates dummy assets from the command line:
//
//   generate <folder with the Core UPKs> <output folder> <packages>...

#include "Generator.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "generate <folder with the Core UPKs> <output folder> <packages>...\n";
        return 2;
    }
    try {
        // Also UDK's compiled scripts, or those from scripts.py
        std::vector<std::filesystem::path> scripts;
        for (const auto& file : std::filesystem::directory_iterator(argv[1])) {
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
        for (int i = 3; i < argc; ++i) {
            try {
                const dummyassets::GeneratedPackage package = generator.generate(argv[i], {});
                std::cout << dummyassets::describe(package);
                if (!package.data.empty()) {
                    dummyassets::save(package, argv[2]);
                }
            }
            catch (const std::exception& e) {
                std::cout << argv[i] << ": " << e.what() << "\n";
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
