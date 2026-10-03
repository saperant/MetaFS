#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RemoteAccessApi.hpp"
#include "adapters/cli/Cli.hpp"
#include "core/entities/Errors.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

// Check if a string is a PostgreSQL connection string
[[maybe_unused]] static bool isPostgresConnectionString(const std::string& s) {
    return s.find("postgresql://") == 0 || s.find("postgres://") == 0 ||
           s.find("host=") != std::string::npos || s.find("dbname=") != std::string::npos;
}

// Conditionally include PostgreSQL support
#ifdef METAFS_WITH_POSTGRES
#include "accessapi/PgAccessApi.hpp"
#endif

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
        // `mfs version` answers before any API or storage root exists,
        // so it works on an unconfigured machine.
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a.empty() || a[0] == '-') continue;
            if (a == "version") {
                std::cout << "mfs " << METAFS_VERSION << "\n";
                return 0;
            }
            break;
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
            auto remoteApi = std::make_shared<metafs::RemoteAccessApi>(host, port);
            // the session token from `mfs login` (or --token) authenticates
            // every RPC call (security plan: network mode is authenticated)
            std::string token;
            for (int i = 1; i < argc; ++i) {
                std::string a = argv[i];
                if (a == "--token" && i + 1 < argc) {
                    token = argv[++i];
                } else if (a.rfind("--token=", 0) == 0) {
                    token = a.substr(std::string("--token=").size());
                }
            }
            if (!token.empty()) remoteApi->setToken(token);
            api = remoteApi;
        } else {
            const char* root = std::getenv("METAFS_ROOT");
            const char* db = std::getenv("METAFS_DB");
            
#ifdef METAFS_WITH_POSTGRES
            if (db && isPostgresConnectionString(db)) {
                // Use PostgreSQL
                metafs::PgAccessApi::Options opts;
                opts.connectionString = db;
                if (root) opts.storageRoot = root;
                opts.authEnabled = false;  // Local mode uses ambient OS user
                api = std::make_shared<metafs::PgAccessApi>(opts);
            } else {
                // Use SQLite (default)
                metafs::LocalAccessApi::Options opts;
                if (root) opts.root = root;
                if (db) opts.dbPath = db;
                opts.authEnabled = false;  // Local mode uses ambient OS user, not network auth
                api = std::make_shared<metafs::LocalAccessApi>(opts);
            }
#else
            // PostgreSQL not enabled, use SQLite only
            metafs::LocalAccessApi::Options opts;
            if (root) opts.root = root;
            if (db) opts.dbPath = db;
            opts.authEnabled = false;
            api = std::make_shared<metafs::LocalAccessApi>(opts);
#endif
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
