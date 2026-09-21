#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RemoteAccessApi.hpp"
#include "adapters/web/WebServer.hpp"
#include "core/entities/Errors.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::string bind = "127.0.0.1";
    uint16_t port = 21081;
    std::string remote;
    std::string root;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto takeValue = [&]() -> std::string {
            return i + 1 < argc ? argv[++i] : "";
        };
        if (a == "--bind") {
            bind = takeValue();
        } else if (a.rfind("--bind=", 0) == 0) {
            bind = a.substr(7);
        } else if (a == "--port") {
            port = static_cast<uint16_t>(std::stoul(takeValue()));
        } else if (a.rfind("--port=", 0) == 0) {
            port = static_cast<uint16_t>(std::stoul(a.substr(7)));
        } else if (a == "--remote" && i + 1 < argc) {
            remote = argv[++i];
        } else if (a.rfind("--remote=", 0) == 0) {
            remote = a.substr(std::string("--remote=").size());
        } else if (a == "--root") {
            root = takeValue();
        } else if (a.rfind("--root=", 0) == 0) {
            root = a.substr(7);
        }
    }
    try {
        metafs::AccessApiPtr api;
        if (!remote.empty()) {
            auto colon = remote.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "metafs-web: --remote expects host:port\n";
                return 1;
            }
            api = std::make_shared<metafs::RemoteAccessApi>(
                remote.substr(0, colon),
                static_cast<uint16_t>(
                    std::stoul(remote.substr(colon + 1))));
        } else {
            metafs::LocalAccessApi::Options opts;
            if (root.empty()) {
                const char* r = std::getenv("METAFS_ROOT");
                if (r) root = r;
            }
            opts.root = root;
            const char* db = std::getenv("METAFS_DB");
            if (db) opts.dbPath = db;
            opts.authEnabled = true;  // web mode requires auth
            api = std::make_shared<metafs::LocalAccessApi>(opts);
        }
        metafs::WebServer server(api, bind, port);
        std::cerr << "metafs-web listening on " << bind << ":" << port
                  << " (JWT auth; loopback default)\n";
        server.serve();
        return 0;
    } catch (const metafs::Error& e) {
        std::cerr << "metafs-web: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "metafs-web: " << e.what() << "\n";
        return 1;
    }
}
