#include "TestMain.hpp"

#include "adapters/cli/SmartValues.hpp"
#include "adapters/geo/GeonamesLookup.hpp"
#include "adapters/geo/NominatimLookup.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/entities/Query.hpp"
#include "core/usecases/AccessService.hpp"
#include <cmath>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/','t','m','p','/','m','e','t','a','f','s','-','g',
                          'e','o','X','X','X','X','X','X','\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    AuthContext ctx;
    Fixture()
        : root(mkTempDir()),
          sqlite(std::make_shared<db::SqliteDatabase>(root + "/t.db")),
          storage(std::make_shared<storage::LocalStorage>(root + "/store")) {
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        access->setGeoLookup(geo::makeGeonamesLookup(""));
        ctx.username = "admin";
        ctx.isAdmin = true;
    }
    std::string put(const std::string& name) {
        std::string data = "data-" + name;
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()),
                                    "text/plain");
        return meta.get("uid").asString();
    }
};

}  // namespace

TEST(geo_distance_haversine) {
    // Berlin (52.52, 13.405) to Paris (48.857, 2.352): ~878 km
    double d = Query::distanceMeters(52.520008, 13.404954, 48.856613,
                                      2.352222);
    CHECK(d > 870000 && d < 885000);
    // zero distance to itself
    CHECK(Query::distanceMeters(48.856613, 2.352222, 48.856613, 2.352222) <
          1.0);
}

TEST(geo_lookup_resolves_cities) {
    auto lookup = geo::makeGeonamesLookup("");
    geo::Place p;
    CHECK(lookup->resolve("Berlin", "", p));
    CHECK_EQ(p.country, std::string("DE"));
    CHECK(p.lat > 52 && p.lat < 53);
    CHECK(p.lon > 13 && p.lon < 14);
    // case-insensitive
    CHECK(lookup->resolve("berlin", "", p));
    // unknown city
    CHECK(!lookup->resolve("Nocityofthisname12345", "", p));
    // country disambiguation: Vienna/AT is the big one, Vienna/US is not
    CHECK(lookup->resolve("Vienna", "AT", p));
    CHECK_EQ(p.country, std::string("AT"));
    CHECK(lookup->resolve("Vienna", "US", p));
    CHECK_EQ(p.country, std::string("US"));
    CHECK(std::abs(p.lat - 38.901225) < 0.01);
}

TEST(geo_lookup_nearest_city) {
    auto lookup = geo::makeGeonamesLookup("");
    geo::Place p;
    // Vienna coordinates: the closest fallback city is Vienna/AT
    CHECK(lookup->nearest(48.2082, 16.3738, p));
    CHECK_EQ(p.city, std::string("Vienna"));
    CHECK_EQ(p.country, std::string("AT"));
    // a few km off New York still finds New York
    CHECK(lookup->nearest(40.75, -73.99, p));
    CHECK_EQ(p.city, std::string("New York"));
    CHECK_EQ(p.country, std::string("US"));
    // southern hemisphere: Sydney
    CHECK(lookup->nearest(-33.87, 151.21, p));
    CHECK_EQ(p.city, std::string("Sydney"));
    CHECK_EQ(p.country, std::string("AU"));
}

TEST(geo_lookup_loads_tsv_dump) {
    std::string dir = mkTempDir();
    std::string path = dir + "/cities.txt";
    // cities500-style TSV: name \t alt \t ... positionally:
    // col0 name, col1 alternates, col2 feature, col3 lat, col4 lon,
    // col7 country, col13 population
    std::string tsv =
        "Testburg\t\tP\t1.25\t2.5\tPPLC\t\tXX\t\t\t\t\t\t999\t\t\t";
    { std::ofstream f(path); f << tsv; }
    auto lookup = geo::makeGeonamesLookup(path);
    geo::Place p;
    CHECK(lookup->resolve("testburg", "", p));
    CHECK(std::abs(p.lat - 1.25) < 1e-9);
    CHECK(std::abs(p.lon - 2.5) < 1e-9);
    CHECK_EQ(p.country, std::string("XX"));
}

TEST(geo_meta_set_enriches_city_to_coordinates) {
    Fixture f;
    f.access->volumeCreate(f.ctx, "v");
    std::string uid = f.put("photo.jpg");
    Json patch = Json::makeObject();
    Json loc = Json::makeObject();
    loc.set("city", "Berlin");
    patch.set("location", loc);
    f.access->itemMetaSet(f.ctx, "v", uid, patch, {});
    Json meta = f.access->itemMeta(f.ctx, "v", uid);
    Json stored = meta.get("location");
    CHECK_EQ(stored.get("city").asString(), std::string("Berlin"));
    CHECK_EQ(stored.get("country").asString(), std::string("DE"));
    CHECK(stored.get("lat").asNumber(0) > 52);
    CHECK(stored.get("long").asNumber(0) > 13);
    // explicit lat is not overwritten
    Json patch2 = Json::makeObject();
    Json loc2 = Json::makeObject();
    loc2.set("city", "Paris");
    loc2.set("lat", 10.0);
    loc2.set("long", 20.0);
    patch2.set("location", loc2);
    f.access->itemMetaSet(f.ctx, "v", uid, patch2, {});
    Json meta2 = f.access->itemMeta(f.ctx, "v", uid);
    CHECK(meta2.getPath("location.lat").asNumber(0) == 10.0);
    CHECK(meta2.getPath("location.long").asNumber(0) == 20.0);
    // country disambiguation on write
    std::string uid2 = f.put("photo2.jpg");
    Json patch3 = Json::makeObject();
    Json loc3 = Json::makeObject();
    loc3.set("city", "Vienna");
    loc3.set("country", "US");
    patch3.set("location", loc3);
    f.access->itemMetaSet(f.ctx, "v", uid2, patch3, {});
    Json meta3 = f.access->itemMeta(f.ctx, "v", uid2);
    CHECK(std::abs(meta3.getPath("location.lat").asNumber(0) - 38.901225) <
          0.01);
}

TEST(geo_find_by_city_and_near) {
    Fixture f;
    f.access->volumeCreate(f.ctx, "v");
    // three photos: Berlin, Paris, Sydney
    std::string berlin = f.put("berlin.jpg");
    std::string paris = f.put("paris.jpg");
    std::string sydney = f.put("sydney.jpg");
    auto setCity = [&](const std::string& uid, const std::string& city) {
        Json patch = Json::makeObject();
        Json loc = Json::makeObject();
        loc.set("city", city);
        patch.set("location", loc);
        f.access->itemMetaSet(f.ctx, "v", uid, patch, {});
    };
    setCity(berlin, "Berlin");
    setCity(paris, "Paris");
    setCity(sydney, "Sydney");

    // find {"location": {"city": "Berlin"}} -> only the berlin photo
    Json q = Json::makeObject();
    Json loc = Json::makeObject();
    loc.set("city", "Berlin");
    q.set("location", loc);
    Json hits = f.access->itemFind(f.ctx, "v", q, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), std::string("berlin.jpg"));

    // near query within 500km of Paris catches Paris but not Berlin (~878km)
    Json q2 = Json::makeObject();
    Json near = Json::makeObject();
    Json coord = Json::makeObject();
    coord.set("lat", 48.856613);
    coord.set("long", 2.352222);
    coord.set("dist", 500000.0);
    near.set("$near", coord);
    q2.set("location.lat", near);
    Json hits2 = f.access->itemFind(f.ctx, "v", q2, "", false, 0, -1);
    CHECK_EQ(hits2.size(), size_t(1));
    CHECK_EQ(hits2.array()[0].get("name").asString(), std::string("paris.jpg"));

    // 1000km range catches both Paris and Berlin
    coord.set("dist", 1000000.0);
    Json hits3 = f.access->itemFind(f.ctx, "v", q2, "", false, 0, -1);
    CHECK_EQ(hits3.size(), size_t(2));

    // city + dist via expandLocationQuery (CLI location:city=X,dist=200km)
    Json q4 = Json::makeObject();
    Json loc4 = Json::makeObject();
    loc4.set("city", "Paris");
    loc4.set("dist", 200000.0);
    q4.set("location", loc4);
    Json hits4 = f.access->itemFind(f.ctx, "v", q4, "", false, 0, -1);
    CHECK_EQ(hits4.size(), size_t(1));
    CHECK_EQ(hits4.array()[0].get("name").asString(), std::string("paris.jpg"));

    // unknown city resolves to nothing (no crash, no matches)
    Json q5 = Json::makeObject();
    Json loc5 = Json::makeObject();
    loc5.set("city", "Nocityofthisname12345");
    q5.set("location", loc5);
    Json hits5 = f.access->itemFind(f.ctx, "v", q5, "", false, 0, -1);
    CHECK_EQ(hits5.size(), size_t(0));
}

TEST(geo_cli_location_terms) {
    // bare city: server-side resolution via {"location": {"city": ...}}
    Json q = termToQuery("location:Berlin");
    CHECK(q.contains("location"));
    CHECK_EQ(q.getPath("location.city").asString(), std::string("Berlin"));
    double dist = q.getPath("location.dist").asNumber(-1);
    CHECK(dist == 10000.0); // spec default: 10km
    // explicit city + distance
    Json q2 = termToQuery("location:city=Denver,dist=130mi");
    CHECK_EQ(q2.getPath("location.city").asString(), std::string("Denver"));
    double dist2 = q2.getPath("location.dist").asNumber(0);
    CHECK(dist2 > 209000 && dist2 < 210000); // 130mi ~ 209215m
    // raw coordinates -> $near (query keys are literal "location.lat";
    // the dotted form resolves against nested item metadata on match)
    Json q3 = termToQuery("location:lat=40,long=7");
    CHECK(q3.contains("location.lat"));
    Json near3 = q3.get("location.lat").get("$near");
    CHECK(near3.isObject());
    CHECK_EQ(near3.get("lat").asNumber(0), 40.0);
    CHECK_EQ(near3.get("long").asNumber(0), 7.0);
    // bare "location:" -> $exists on location.lat
    Json q4 = termToQuery("location:");
    Json latCond = q4.get("location.lat");
    CHECK(latCond.get("$exists").asInt(0) == 1);
    // country disambiguation
    Json q5 = termToQuery("location:city=Vienna,country=US");
    CHECK_EQ(q5.getPath("location.country").asString(), std::string("US"));
    // works inside termsToQuery AND-composition
    std::vector<std::string> fts;
    Json combined = termsToQuery({"location:Berlin", "mime:image/jpeg"}, fts);
    CHECK(combined.contains("$and"));
}

TEST(geo_nominatim_stub_lookup_and_cache) {
    std::string dir = mkTempDir();
    std::string stub = dir + "/geocoder.sh";
    std::string calls = dir + "/calls";
    {
        std::ofstream f(stub);
        f << "#!/bin/sh\n"
          << "echo x >> " << calls << "\n"
          << "case \"$1\" in\n"
          << "  *lat=60.17*) echo '{\"address\":{\"town\":\"Turku\","
             "\"country_code\":\"FI\"}}' ;;\n"
          << "  *) echo '{\"address\":{}}' ;;\n"
          << "esac\n";
    }
    ::chmod(stub.c_str(), 0755);

    std::string cachePath = dir + "/geocache.tsv";
    geo::NominatimLookup lookup(cachePath, "/bin/sh " + stub + " URL");
    geo::Place p;
    CHECK(lookup.nearest(60.17, 24.94, p));
    CHECK_EQ(p.city, std::string("Turku"));
    CHECK_EQ(p.country, std::string("FI"));

    // the second lookup in the same ~1 km cell comes from the cache:
    // the stub is not called again
    CHECK(lookup.nearest(60.1701, 24.9402, p));
    CHECK_EQ(p.city, std::string("Turku"));
    std::ifstream in(calls);
    std::string line;
    int count = 0;
    while (std::getline(in, line)) ++count;
    CHECK_EQ(count, 1);

    // the cache survives a fresh instance (persisted file)
    geo::NominatimLookup second(cachePath, "/bin/false URL");
    CHECK(second.nearest(60.17, 24.94, p));
    CHECK_EQ(p.city, std::string("Turku"));

    // name -> coordinates stays with the local dump
    CHECK(!lookup.resolve("Turku", "FI", p));
}

TEST(geo_lookup_chain_falls_back) {
    std::string dir = mkTempDir();
    // a remote that always fails, the local fallback table behind it
    geo::GeoLookupChain chain(
        std::make_unique<geo::NominatimLookup>(dir + "/geocache.tsv",
                                                "/bin/false URL"),
        geo::makeGeonamesLookup(""));
    geo::Place p;
    CHECK(chain.nearest(48.2082, 16.3738, p));
    CHECK_EQ(p.city, std::string("Vienna"));
    // resolve goes through the chain to the local dump
    CHECK(chain.resolve("vienna", "AT", p));
    CHECK(std::abs(p.lat - 48.208174) < 1e-6);
}

int main() { return metatest::runAll("geo"); }
