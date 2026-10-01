#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RemoteAccessApi.hpp"
#include "adapters/fuse/FuseAdapter.hpp"
#include "core/entities/Errors.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    std::string remote;
    std::string volume;
    // Build filtered argv without --volume and --remote arguments
    // fuse_main doesn't understand our custom arguments
    std::vector<std::string> fuseArgv;
    fuseArgv.push_back(argv[0]);  // program name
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
        } else {
            fuseArgv.push_back(a);
        }
    }
    if (volume.empty()) {
        std::cerr << "metafs-fuse: --volume=<vol> is required\n";
        return 1;
    }
    try {
        metafs::LocalAccessApi::Options opts;
        if (!remote.empty()) {
            auto colon = remote.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "metafs-fuse: --remote expects host:port\n";
                return 1;
            }
        }
        const char* root = std::getenv("METAFS_ROOT");
        if (root) opts.root = root;
        const char* db = std::getenv("METAFS_DB");
        if (db) opts.dbPath = db;
        // The API is created lazily, on first use inside the mounted
        // daemon: libfuse daemonizes by fork()ing, and a SQLite
        // connection carried across a fork serves a stale WAL
        // snapshot forever. No connection may survive that fork: the
        // volume is verified with a throwaway connection that is
        // closed before fuse_main().
        std::function<metafs::AccessApiPtr()> factory;
        if (!remote.empty()) {
            auto colon = remote.rfind(':');
            std::string host = remote.substr(0, colon);
            uint16_t port = static_cast<uint16_t>(
                std::stoul(remote.substr(colon + 1)));
            factory = [host, port] {
                return std::make_shared<metafs::RemoteAccessApi>(host,
                                                                  port);
            };
        } else {
            factory = [opts] {
                return std::make_shared<metafs::LocalAccessApi>(opts);
            };
        }
        // volume must exist (security plan §6)
        {
            metafs::AccessApiPtr check = factory();
            check->volumeInfo(volume);
        }
        metafs::FuseAdapter adapter(factory, volume);
        // Build argv for fuse_main
        std::vector<char*> fuseArgvPtrs;
        for (auto& s : fuseArgv) {
            fuseArgvPtrs.push_back(&s[0]);
        }
        return adapter.run(static_cast<int>(fuseArgvPtrs.size()), fuseArgvPtrs.data());
    } catch (const metafs::Error& e) {
        std::cerr << "metafs-fuse: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "metafs-fuse: " << e.what() << "\n";
        return 1;
    }
}
