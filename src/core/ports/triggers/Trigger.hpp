#pragma once
#include "core/entities/Json.hpp"
#include <string>
#include <vector>

namespace metafs {
namespace trigger {

// Trigger port (spec programming guide 1.1: "a trigger is an event which
// occurred to an item or the volume itself"). Implementations live in the
// adapter layer; the core only sees this interface. Unlike extractors,
// triggers do not return a metadata patch: they react to events (notify,
// index externally, kick off jobs, enforce policy).
//
// Event names (spec 1.1.1/1.1.3 subset):
//   item:    create, update, delete, undelete, purge, mkdir, meta, open
//   volume:  init, fsck, fsinfo, format
// The context is a JSON object describing the event:
//   { "event": "...", "vol": "...", "uid": "...", "name": "...",
//     "mime": "...", "meta": {...}, "keys": ["a.b", ...] }
class Trigger {
public:
    virtual ~Trigger() = default;
    // Unique trigger name (also the config key / mtrigger handler name).
    virtual std::string name() const = 0;
    // Events this trigger wants to observe (empty = all events).
    virtual std::vector<std::string> events() const = 0;
    // React to the event. Must not throw; failures are isolated by the
    // TriggerService and reported in the fire report.
    virtual void fire(const std::string& event, const Json& context) = 0;
};

}  // namespace trigger
}  // namespace metafs
