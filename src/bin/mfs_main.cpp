#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RemoteAccessApi.hpp"
#include "adapters/cli/Cli.hpp"
#include "core/entities/Errors.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    try {
        std::string remote;
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--remote" && i + 1 < argc) {
                remote = argv[++i];
            } else if (a.rfind("--remote=", 0) == 0) {
                remote = a.substr(std::string("--remote=").size());
            }
        }
        metafs::AccessApiPtr api;
        if (!remote.empty()) {
            auto colon = remote.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "mfs: --remote expects host:port\n";
                return 1;
            }
            std::string host = remote.substr(0, colon);
            uint16_t port = static_cast<uint16_t>(
                std::stoul(remote.substr(colon + 1)));
            api = std::make_shared<metafs::RemoteAccessApi>(host, port);
        } else {
            metafs::LocalAccessApi::Options opts;
            const char* root = std::getenv("METAFS_ROOT");
            if (root) opts.root = root;
            const char* db = std::getenv("METAFS_DB");
            if (db) opts.dbPath = db;
            opts.authEnabled = false;  // Local mode uses ambient OS user, not network auth
            api = std::make_shared<metafs::LocalAccessApi>(opts);
        }
        metafs::Cli cli(api);
        return cli.run(argc, argv);
    } catch (const metafs::Error& e) {
        std::cerr << "mfs: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "mfs: " << e.what() << "\n";
        return 1;
    }
}
