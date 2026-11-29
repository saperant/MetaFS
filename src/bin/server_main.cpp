#include "accessapi/LocalAccessApi.hpp"
#include "accessapi/RpcServer.hpp"
#include "adapters/extractors/BuiltInExtractors.hpp"
#include "adapters/compress/ZlibCompressor.hpp"
#include "adapters/extractors/BuiltInAudioFormats.hpp"
#include "adapters/extractors/BuiltInTextProviders.hpp"
#include "adapters/extractors/BuiltInTextSemantics.hpp"
#include "adapters/extractors/CommandCitationProvider.hpp"
#include "adapters/extractors/CommandSemanticsProvider.hpp"
#include "adapters/sqlauth/SqlAuthenticator.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "adapters/geo/GeonamesLookup.hpp"
#include "adapters/geo/NominatimLookup.hpp"
#include "adapters/triggers/CommandTriggers.hpp"
#include "core/usecases/ArchiveService.hpp"
#include "core/usecases/TriggerService.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/AuthService.hpp"
#include "adapters/thumbs/BuiltInThumbs.hpp"
#include "adapters/thumbs/CommandPosterProvider.hpp"
#include "core/usecases/ExtractionService.hpp"
#include "adapters/extractors/CommandTextProvider.hpp"
#include "core/usecases/ThumbService.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/opensslcrypto/OpenSslCrypto.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::string bind = "127.0.0.1";
    uint16_t port = 21080;
    std::string root;
    std::string dbPath;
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
        } else if (a == "--root") {
            root = takeValue();
        } else if (a.rfind("--root=", 0) == 0) {
            root = a.substr(7);
        } else if (a == "--db") {
            dbPath = takeValue();
        } else if (a.rfind("--db=", 0) == 0) {
            dbPath = a.substr(5);
        }
    }
    if (root.empty()) {
        const char* r = std::getenv("METAFS_ROOT");
        root = r ? r : "/var/lib/metafs";
    }
    if (dbPath.empty()) dbPath = root + "/metafs.db";

    try {
        auto sqlite = std::make_shared<metafs::db::SqliteDatabase>(dbPath);
        auto storage =
            std::make_shared<metafs::storage::LocalStorage>(root);
        auto crypto = std::make_shared<metafs::crypto::OpenSslCrypto>();
        auto authenticator =
            std::make_shared<metafs::auth::SqlAuthenticator>(sqlite, crypto);
        auto access = std::make_shared<metafs::AccessService>(
            sqlite, sqlite, storage);
        access->setUserRepository(sqlite);
        auto extraction =
            std::make_shared<metafs::ExtractionService>(sqlite, storage);
        for (auto& ex : metafs::extract::makeBuiltInExtractors())
            extraction->registerExtractor(ex);
        for (auto& ex : metafs::extract::makeAudioFormatExtractors())
            extraction->registerExtractor(ex);
        for (auto& ex : metafs::extract::loadCommandExtractors(
                 root + "/extractors.json"))
            extraction->registerExtractor(ex);
        access->setExtractionService(extraction);
        access->setTextProvider(metafs::extract::defaultTextProviders(
            metafs::extract::textProviderFromEnv()));
        if (auto sp = metafs::extract::semanticsProviderFromEnv())
            access->setSemanticsProvider(sp);
        access->setBuiltinSemanticsProvider(
            std::make_shared<metafs::extract::BuiltInTextSemantics>());
        if (auto cp = metafs::extract::citationProviderFromEnv())
            access->setCitationProvider(cp);
        auto thumbs = std::make_shared<metafs::ThumbService>(
            sqlite, storage, metafs::thumb::makeBuiltInThumbGenerator());
        const char* square = std::getenv("METAFS_THUMB_SQUARE");
        if (square && *square && *square != '0')
            thumbs->setPadToSquare(true);
        if (auto pp = metafs::thumb::posterProviderFromEnv())
            thumbs->setPosterProvider(pp);
        access->setThumbService(thumbs);
        auto triggers = std::make_shared<metafs::TriggerService>();
        for (auto& t : metafs::trigger::loadCommandTriggers(
                 root + "/triggers.json"))
            triggers->registerTrigger(t);
        access->setTriggerService(triggers);
        auto archive =
            std::make_shared<metafs::ArchiveService>(sqlite, storage);
        if (auto zc = metafs::compress::makeZlibCompressor())
            archive->setCompressor(zc);  // marc +z (US-39)
        access->setArchiveService(archive);
        access->setGeoLookup(metafs::geo::makeGeoLookup(root));
        auto auth = std::make_shared<metafs::AuthService>(authenticator,
                                                           sqlite, crypto);
        metafs::RpcServer server(access, auth, bind, port);
        std::cerr << "metafs-server listening on " << bind << ":" << port
                  << " (loopback by default; use TLS when binding other "
                     "addresses)\n";
        server.serve();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "metafs-server: " << e.what() << "\n";
        return 1;
    }
}
