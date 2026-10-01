#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include <sys/stat.h>
#include "adapters/triggers/CommandTriggers.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/TriggerService.hpp"
#include <fstream>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/','t','m','p','/','m','e','t','a','f','s','-','t',
                          'r','i','g','X','X','X','X','X','X','\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

// In-memory trigger recording events for assertions.
struct RecordingTrigger : public trigger::Trigger {
    std::string name() const override { return "recorder"; }
    std::vector<std::string> events() const override { return {}; }
    void fire(const std::string& event, const Json& context) override {
        seen.push_back(event);
        contexts.push_back(context);
    }
    std::vector<std::string> seen;
    std::vector<Json> contexts;
};

// Always-throwing trigger to prove failure isolation.
struct ThrowingTrigger : public trigger::Trigger {
    std::string name() const override { return "thrower"; }
    std::vector<std::string> events() const override { return {}; }
    void fire(const std::string&, const Json&) override {
        throw std::runtime_error("boom");
    }
};

// Only reacts to the "mounted" volume event (exercises event filtering).
struct MountedOnlyTrigger : public trigger::Trigger {
    std::string name() const override { return "mounted-only"; }
    std::vector<std::string> events() const override { return {"mounted"}; }
    void fire(const std::string& event, const Json& context) override {
        seen.push_back(event);
        vol = context.get("vol").asString();
    }
    std::vector<std::string> seen;
    std::string vol;
};

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    std::shared_ptr<TriggerService> triggers;
    std::shared_ptr<RecordingTrigger> recorder;
    AuthContext ctx;
    Fixture()
        : root(mkTempDir()),
          sqlite(std::make_shared<db::SqliteDatabase>(root + "/t.db")),
          storage(std::make_shared<storage::LocalStorage>(root + "/store")),
          recorder(std::make_shared<RecordingTrigger>()) {
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        triggers = std::make_shared<TriggerService>();
        triggers->registerTrigger(recorder);
        triggers->registerTrigger(std::make_shared<ThrowingTrigger>());
        access->setTriggerService(triggers);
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

TEST(trigger_item_lifecycle_events) {
    Fixture f;
    f.access->volumeCreate(f.ctx, "v");
    // create
    std::string uid = f.put("a.txt");
    CHECK(f.recorder->seen.size() >= 1);
    CHECK_EQ(f.recorder->seen[0], std::string("create"));
    CHECK_EQ(f.recorder->contexts[0].get("uid").asString(), uid);
    CHECK_EQ(f.recorder->contexts[0].get("event").asString(),
             std::string("create"));
    // meta (with altered keys)
    size_t before = f.recorder->seen.size();
    Json patch = Json::makeObject();
    patch.set("title", "hello");
    f.access->itemMetaSet(f.ctx, "v", uid, patch, {});
    CHECK_EQ(f.recorder->seen.size(), before + 1);
    CHECK_EQ(f.recorder->seen[before], std::string("meta"));
    Json keys = f.recorder->contexts[before].get("keys");
    CHECK_EQ(keys.size(), size_t(1));
    CHECK_EQ(keys.array()[0].asString(), std::string("title"));
    // open
    before = f.recorder->seen.size();
    std::string sink;
    f.access->itemGetContent(f.ctx, "v", uid,
                             [&sink](const uint8_t* p, int64_t n) {
                                 sink.append(reinterpret_cast<const char*>(p),
                                             static_cast<size_t>(n));
                             });
    CHECK_EQ(f.recorder->seen[before], std::string("open"));
    // mkdir
    before = f.recorder->seen.size();
    f.access->itemPutFolder(f.ctx, "v", "0", "folder1");
    CHECK_EQ(f.recorder->seen[before], std::string("mkdir"));
    // delete
    before = f.recorder->seen.size();
    f.access->itemRm(f.ctx, "v", uid);
    CHECK_EQ(f.recorder->seen[before], std::string("delete"));
    // undelete
    before = f.recorder->seen.size();
    f.access->itemUndelete(f.ctx, "v", uid);
    CHECK_EQ(f.recorder->seen[before], std::string("undelete"));
    // purge
    before = f.recorder->seen.size();
    f.access->itemPurge(f.ctx, "v", uid);
    CHECK_EQ(f.recorder->seen[before], std::string("purge"));
}

TEST(trigger_failures_are_isolated) {
    Fixture f;
    f.access->volumeCreate(f.ctx, "v");
    Json errors = Json::makeArray();
    std::string uid = f.put("b.txt");
    // the ThrowingTrigger fired on the same events; the put must have
    // succeeded anyway and the recorder must still have been called
    CHECK(!uid.empty());
    CHECK(f.recorder->seen.size() >= 1);
    // manual fire collects the thrower's error
    Json report = f.access->itemTrigger(f.ctx, "v", "thrower", "update", uid);
    CHECK_EQ(report.get("fired").asInt(0), 1);
    CHECK_EQ(report.get("errors").size(), size_t(1));
    CHECK_EQ(report.get("errors").array()[0].get("trigger").asString(),
             std::string("thrower"));
    // fire to all handlers: both fire, thrower's error is reported
    Json report2 = f.access->itemTrigger(f.ctx, "v", "", "update", uid);
    CHECK_EQ(report2.get("fired").asInt(0), 2);
    CHECK_EQ(report2.get("errors").size(), size_t(1));
}

TEST(trigger_manual_fire_and_report) {
    Fixture f;
    f.access->volumeCreate(f.ctx, "v");
    std::string uid = f.put("c.txt");
    size_t before = f.recorder->seen.size();
    Json report = f.access->itemTrigger(f.ctx, "v", "recorder", "update",
                                        uid);
    CHECK_EQ(report.get("fired").asInt(0), 1);
    CHECK_EQ(report.get("errors").size(), size_t(0));
    CHECK_EQ(f.recorder->seen[before], std::string("update"));
    // volume-level fire (no uid)
    Json report2 = f.access->itemTrigger(f.ctx, "v", "", "init", "");
    CHECK_EQ(report2.get("fired").asInt(0), 2); // recorder + thrower
    // triggers listing
    Json list = f.access->triggersReport();
    CHECK_EQ(list.size(), size_t(2));
    CHECK_EQ(list.array()[0].get("name").asString(),
             std::string("recorder"));
}

TEST(trigger_command_plugins_from_config) {
    // build a triggers.json with a command that appends the event context
    // to a log file
    std::string dir = mkTempDir();
    std::string log = dir + "/events.log";
    std::string script = dir + "/log.sh";
    {
        std::ofstream f(script);
        f << "#!/bin/sh\necho \"$1\" >> " << log << "\n";
    }
    ::chmod(script.c_str(), 0755);
    {
        std::ofstream f(dir + "/triggers.json");
        f << "[{\"name\":\"logger\",\"events\":[\"update\",\"mkdir\"],"
          << "\"command\":\"" << script << "\"}]";
    }
    auto plugins = trigger::loadCommandTriggers(dir + "/triggers.json");
    CHECK_EQ(plugins.size(), size_t(1));
    CHECK_EQ(plugins[0]->name(), std::string("logger"));
    CHECK_EQ(plugins[0]->events().size(), size_t(2));
    // fire through a TriggerService
    TriggerService svc;
    for (auto& t : plugins) svc.registerTrigger(t);
    Item item;
    Json meta = Json::makeObject();
    meta.set("uid", "abc123");
    item = Item(meta);
    item.setUid("abc123");
    CHECK(svc.hasObservers("update"));
    CHECK(svc.hasObservers("mkdir"));
    CHECK(!svc.hasObservers("delete"));
    int fired = svc.fireEvent("update", "v", item);
    CHECK_EQ(fired, 1);
    // the log must contain the context JSON
    std::ifstream in(log);
    std::string line((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    CHECK(line.find("abc123") != std::string::npos);
    CHECK(line.find("update") != std::string::npos);
    // failing command reports an error but does not throw
    {
        std::ofstream f(dir + "/bad.json");
        f << "[{\"name\":\"bad\",\"events\":[\"update\"],"
          << "\"command\":\"false\"}]";
    }
    auto bad = trigger::loadCommandTriggers(dir + "/bad.json");
    CHECK_EQ(bad.size(), size_t(1));
    TriggerService svc2;
    for (auto& t : bad) svc2.registerTrigger(t);
    Json errors = Json::makeArray();
    int fired2 = svc2.fireEvent("update", "v", item, {}, &errors);
    CHECK_EQ(fired2, 1);
    CHECK_EQ(errors.size(), size_t(1));
}

TEST(trigger_localapi_wires_config) {
    // LocalAccessApi must load <root>/triggers.json plugins
    std::string root = mkTempDir();
    {
        std::ofstream f(root + "/triggers.json");
        f << "[{\"name\":\"hook\",\"events\":[\"update\"],\"command\":\"true\"}]";
    }
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/api.db";
    auto api = std::make_shared<LocalAccessApi>(opts);
    Json list = api->triggersReport();
    CHECK_EQ(list.size(), size_t(1));
    CHECK_EQ(list.array()[0].get("name").asString(), std::string("hook"));
}

TEST(trigger_volume_events_fire_with_context) {
    TriggerService service;
    auto recorder = std::make_shared<RecordingTrigger>();
    service.registerTrigger(recorder);
    service.registerTrigger(std::make_shared<ThrowingTrigger>());
    auto mountedOnly = std::make_shared<MountedOnlyTrigger>();
    service.registerTrigger(mountedOnly);

    Json errors = Json::makeArray();
    // recorder and thrower want every event; mounted-only filters by name
    int fired = service.fireVolumeEvent("mounted", "beta", &errors);
    CHECK_EQ(fired, int(3));
    CHECK_EQ(recorder->seen.back(), std::string("mounted"));
    CHECK_EQ(recorder->contexts.back().get("vol").asString(),
             std::string("beta"));
    CHECK_EQ(mountedOnly->seen.size(), size_t(1));
    CHECK_EQ(mountedOnly->seen[0], std::string("mounted"));
    CHECK_EQ(mountedOnly->vol, std::string("beta"));
    // the throwing trigger is isolated and reported once
    CHECK_EQ(errors.size(), size_t(1));
    CHECK_EQ(errors.array()[0].get("trigger").asString(),
             std::string("thrower"));
    CHECK_EQ(errors.array()[0].get("error").asString(), std::string("boom"));
    // an unlisted event does not reach the filtered trigger
    fired = service.fireVolumeEvent("dropped", "beta", &errors);
    CHECK_EQ(fired, int(2));
    CHECK_EQ(mountedOnly->seen.size(), size_t(1));
    CHECK_EQ(mountedOnly->seen[0], std::string("mounted"));
    // errorsOut may be null
    CHECK_EQ(service.fireVolumeEvent("dropped", "beta", nullptr), 2);
}

int main() { return metatest::runAll("triggers"); }
