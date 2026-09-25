#pragma once
#include "core/entities/Errors.hpp"
#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/ports/triggers/Trigger.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {

// Registry + dispatcher for the generalized trigger system (spec
// programming guide 1.1). Triggers are plugins (like extractors) that
// react to item and volume events: notifiers, external indexers, watch
// reactions, policy enforcement. The service dispatches events in
// registration order, isolating failures per trigger (a throwing or
// failing trigger never breaks the operation that fired it).
class TriggerService {
public:
    TriggerService() = default;
    void registerTrigger(std::shared_ptr<trigger::Trigger> t);

    // True when at least one registered trigger observes this event.
    bool hasObservers(const std::string& event) const;

    // Dispatch an event to all triggers observing it. Item context is
    // built from the item metadata (uid/name/mime/parent); `keys` is the
    // extra "keys" array for the meta event (spec 1.1.3).
    // Returns the number of triggers fired; errors are collected in
    // errorsOut as { "trigger": name, "error": message } objects.
    int fireEvent(const std::string& event, const std::string& vol,
                  const Item& item,
                  const std::vector<std::string>& keys = {},
                  Json* errorsOut = nullptr);

    // Volume-level (non-item) events: init, fsck, fsinfo, format.
    int fireVolumeEvent(const std::string& event, const std::string& vol,
                        Json* errorsOut = nullptr);

    // Manual fire (spec handbook: `mtrigger [handler] [trigger] [uid]`):
    // dispatch one event to a named trigger (or all when handler is
    // empty). When `item` is null the event is volume-level. Returns a
    // report { "fired": n, "errors": [...] }.
    Json fireManual(const std::string& vol, const std::string& handler,
                    const std::string& event, const Item* item);

    // Trigger listing for `mtrigger` / fsinfo "triggers" section.
    Json triggersReport() const;

    const std::vector<std::shared_ptr<trigger::Trigger>>& triggers() const {
        return triggers_;
    }

private:
    std::vector<std::shared_ptr<trigger::Trigger>> triggers_;
};

}  // namespace metafs
