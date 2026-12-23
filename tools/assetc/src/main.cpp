#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "spes/assets/asset_database.h"
#include "spes/core/log.h"

namespace {

void usage() {
    std::cerr << "Usage:\n"
              << "  spes_assetc import <file.gltf|glb> --root <dir>\n"
              << "  spes_assetc list --root <dir>\n"
              << "  spes_assetc deps <asset-name> --root <dir>\n"
              << "  spes_assetc gc --root <dir>\n";
}

std::string argValue(const std::vector<std::string>& args, std::string_view name) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == name) {
            return args[i + 1];
        }
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        usage();
        return 2;
    }
    const std::string cmd = args[0];
    const std::string root = argValue(args, "--root");
    if (root.empty()) {
        std::cerr << "Missing --root <dir>\n";
        return 2;
    }

    std::pmr::unsynchronized_pool_resource pool;
    spes::assets::AssetDatabase db(root, &pool);
    auto loaded = db.loadManifest();
    if (!loaded) {
        std::cerr << "Failed to load manifest: " << loaded.error().message << "\n";
        return 1;
    }

    if (cmd == "import") {
        if (args.size() < 2) {
            usage();
            return 2;
        }
        auto result = db.importGltf(args[1]);
        if (!result) {
            std::cerr << "Import failed: " << result.error().message << "\n";
            return 1;
        }
        std::cout << "imported model=" << result.value().modelId << " meshes=" << result.value().meshes
                  << " textures=" << result.value().textures << " materials=" << result.value().materials
                  << " cache_hit=" << (result.value().cacheHit ? "true" : "false") << "\n";
        return 0;
    }

    if (cmd == "list") {
        for (const auto& r : db.records()) {
            std::cout << spes::assets::assetTypeName(r.type) << " " << r.name << " id=" << r.id
                      << " content=" << spes::toHex(r.content) << " deps=" << r.dependencies.size() << "\n";
        }
        std::cout << "total=" << db.records().size() << "\n";
        return 0;
    }

    if (cmd == "deps") {
        if (args.size() < 2) {
            usage();
            return 2;
        }
        const auto* rec = db.findByName(args[1]);
        if (rec == nullptr) {
            std::cerr << "Asset not found: " << args[1] << "\n";
            return 1;
        }
        auto order = db.topologicalOrder(rec->id);
        if (!order) {
            std::cerr << "Dependency error: " << order.error().message << "\n";
            return 1;
        }
        for (auto id : order.value()) {
            const auto* r = db.find(id);
            if (r != nullptr) {
                std::cout << spes::assets::assetTypeName(r->type) << " " << r->name << "\n";
            }
        }
        return 0;
    }

    if (cmd == "gc") {
        auto removed = db.garbageCollect();
        if (!removed) {
            std::cerr << "GC failed: " << removed.error().message << "\n";
            return 1;
        }
        std::cout << "removed_objects=" << removed.value().size() << "\n";
        return 0;
    }

    usage();
    return 2;
}
