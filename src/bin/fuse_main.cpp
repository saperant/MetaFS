#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RemoteAccessApi.hpp"
#include "adapters/fuse/FuseAdapter.hpp"
#include "core/entities/Errors.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::string remote;
    std::string volume;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--remote" && i + 1 < argc) {
            remote = argv[++i];
        } else if (a.rfind("--remote=", 0) == 0) {
            remote = a.substr(std::string("--remote=").size());
        } else if (a == "--volume" && i + 1 < argc) {
            volume = argv[++i];
        } else if (a.rfind("--volume=", 0) == 0) {
            volume = a.substr(std::string("--volume=").size());
        }
    }
    if (volume.empty()) {
        std::cerr << "metafs-fuse: --volume=<vol> is required\n";
        return 1;
    }
    try {
        metafs::AccessApiPtr api;
        if (!remote.empty()) {
            auto colon = remote.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "metafs-fuse: --remote expects host:port\n";
                return 1;
            }
            api = std::make_shared<metafs::RemoteAccessApi>(
                remote.substr(0, colon),
                static_cast<uint16_t>(
                    std::stoul(remote.substr(colon + 1))));
        } else {
            metafs::LocalAccessApi::Options opts;
            const char* root = std::getenv("METAFS_ROOT");
            if (root) opts.root = root;
            const char* db = std::getenv("METAFS_DB");
            if (db) opts.dbPath = db;
            api = std::make_shared<metafs::LocalAccessApi>(opts);
        }
        // volume must exist (security plan §6)
        api->volumeInfo(volume);
        metafs::FuseAdapter adapter(api, volume);
        return adapter.run(argc, argv);
    } catch (const metafs::Error& e) {
        std::cerr << "metafs-fuse: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "metafs-fuse: " << e.what() << "\n";
        return 1;
    }
}
