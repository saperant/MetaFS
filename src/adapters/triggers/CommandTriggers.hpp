#pragma once
#include "core/ports/triggers/Trigger.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace trigger {

// External-command trigger plugin: runs an admin-configured command on
// each subscribed event, passing the event context as a single-quoted JSON
// argument (spec handbook 9: handlers are small programs). The command's
// exit status is the trigger result; stdout is discarded.
// Config (triggers.json), mirroring extractors.json:
//   [{"name":"notifier","events":["update","mkdir"],
//     "command":"my-notifier --json"}]
class CommandTrigger : public Trigger {
public:
    CommandTrigger(std::string name, std::vector<std::string> events,
                   std::string command);
    std::string name() const override;
    std::vector<std::string> events() const override;
    void fire(const std::string& event, const Json& context) override;

private:
    std::string name_;
    std::vector<std::string> events_;
    std::string command_;
};

// Load CommandTrigger plugins from a JSON config file (missing file = no
// plugins). Each entry: {"name": str, "events": [names], "command": str}.
// Returns only valid entries; invalid ones are skipped.
std::vector<std::shared_ptr<Trigger>> loadCommandTriggers(
    const std::string& configPath);

}  // namespace trigger
}  // namespace metafs
