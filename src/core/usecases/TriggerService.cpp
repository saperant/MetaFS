#include "core/usecases/TriggerService.hpp"
#include <algorithm>

namespace metafs {

void TriggerService::registerTrigger(std::shared_ptr<trigger::Trigger> t) {
    if (t) triggers_.push_back(std::move(t));
}

bool TriggerService::hasObservers(const std::string& event) const {
    for (const auto& t : triggers_) {
        const auto& evs = t->events();
        if (evs.empty()) return true;
        for (const auto& e : evs)
            if (e == event || e == "*") return true;
    }
    return false;
}

int TriggerService::fireEvent(const std::string& event,
                              const std::string& vol, const Item& item,
                              const std::vector<std::string>& keys,
                              Json* errorsOut) {
    Json context = item.meta();
    context.set("event", event);
    context.set("vol", vol);
    context.set("uid", item.uid());
    if (!keys.empty()) {
        Json arr = Json::makeArray();
        for (const auto& k : keys) arr.push(k);
        context.set("keys", arr);
    }
    int fired = 0;
    for (const auto& t : triggers_) {
        const auto& evs = t->events();
        bool wants = evs.empty();
        for (const auto& e : evs)
            if (e == event || e == "*") wants = true;
        if (!wants) continue;
        ++fired;
        try {
            t->fire(event, context);
        } catch (const std::exception& e) {
            if (errorsOut) {
                Json err = Json::makeObject();
                err.set("trigger", t->name());
                err.set("error", e.what());
                errorsOut->push(err);
            }
        } catch (...) {
            if (errorsOut) {
                Json err = Json::makeObject();
                err.set("trigger", t->name());
                err.set("error", "unknown failure");
                errorsOut->push(err);
            }
        }
    }
    return fired;
}

int TriggerService::fireVolumeEvent(const std::string& event,
                                    const std::string& vol,
                                    Json* errorsOut) {
    Json context = Json::makeObject();
    context.set("event", event);
    context.set("vol", vol);
    int fired = 0;
    for (const auto& t : triggers_) {
        const auto& evs = t->events();
        bool wants = evs.empty();
        for (const auto& e : evs)
            if (e == event || e == "*") wants = true;
        if (!wants) continue;
        ++fired;
        try {
            t->fire(event, context);
        } catch (const std::exception& e) {
            if (errorsOut) {
                Json err = Json::makeObject();
                err.set("trigger", t->name());
                err.set("error", e.what());
                errorsOut->push(err);
            }
        } catch (...) {
            if (errorsOut) {
                Json err = Json::makeObject();
                err.set("trigger", t->name());
                err.set("error", "unknown failure");
                errorsOut->push(err);
            }
        }
    }
    return fired;
}

Json TriggerService::fireManual(const std::string& vol,
                                const std::string& handler,
                                const std::string& event,
                                const Item* item) {
    Json context = item ? item->meta() : Json::makeObject();
    context.set("event", event);
    context.set("vol", vol);
    if (item) context.set("uid", item->uid());
    Json errors = Json::makeArray();
    int fired = 0;
    for (const auto& t : triggers_) {
        if (!handler.empty() && t->name() != handler) continue;
        ++fired;
        try {
            t->fire(event, context);
        } catch (const std::exception& e) {
            Json err = Json::makeObject();
            err.set("trigger", t->name());
            err.set("error", e.what());
            errors.push(err);
        } catch (...) {
            Json err = Json::makeObject();
            err.set("trigger", t->name());
            err.set("error", "unknown failure");
            errors.push(err);
        }
    }
    Json out = Json::makeObject();
    out.set("fired", static_cast<double>(fired));
    out.set("errors", errors);
    return out;
}

Json TriggerService::triggersReport() const {
    Json out = Json::makeArray();
    for (const auto& t : triggers_) {
        Json entry = Json::makeObject();
        entry.set("name", t->name());
        Json evs = Json::makeArray();
        for (const auto& e : t->events()) evs.push(e);
        entry.set("events", evs);
        out.push(entry);
    }
    return out;
}

}  // namespace metafs
