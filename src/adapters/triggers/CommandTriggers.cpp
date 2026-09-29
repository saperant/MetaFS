#include "adapters/triggers/CommandTriggers.hpp"
#include "core/entities/Errors.hpp"
#include <cstdio>
#include <cstdlib>

namespace metafs {
namespace trigger {
namespace {

std::string shellQuote(const std::string& s) {
    return "'" + std::string(s) + "'";
}

}  // namespace

CommandTrigger::CommandTrigger(std::string name,
                               std::vector<std::string> events,
                               std::string command)
    : name_(std::move(name)),
      events_(std::move(events)),
      command_(std::move(command)) {}

std::string CommandTrigger::name() const { return name_; }

std::vector<std::string> CommandTrigger::events() const { return events_; }

void CommandTrigger::fire(const std::string& /*event*/, const Json& context) {
    // Run the configured command with the event context as a single-quoted
    // JSON argument; stdout/stderr are discarded, exit status matters.
    std::string cmd = "(" + command_ + " " +
                      shellQuote(context.dump()) + ") >/dev/null 2>&1";
    int status = std::system(cmd.c_str());
    if (status != 0)
        throw Error(Errc::Io, name_ + " exited with status " +
                                  std::to_string(status));
}

std::vector<std::shared_ptr<Trigger>> loadCommandTriggers(
    const std::string& configPath) {
    std::vector<std::shared_ptr<Trigger>> out;
    Json cfg;
    try {
        cfg = Json::parseFile(configPath);
    } catch (const std::exception&) {
        return out;  // missing/invalid config = no plugins
    }
    if (!cfg.isArray()) return out;
    for (const auto& entry : cfg.array()) {
        if (!entry.isObject()) continue;
        std::string name = entry.get("name").asString("");
        std::string command = entry.get("command").asString("");
        if (name.empty() || command.empty()) continue;
        std::vector<std::string> events;
        Json evs = entry.get("events");
        if (evs.isArray())
            for (const auto& e : evs.array())
                if (e.isString()) events.push_back(e.asString());
        out.push_back(std::make_shared<CommandTrigger>(name, events,
                                                       command));
    }
    return out;
}

}  // namespace trigger
}  // namespace metafs
