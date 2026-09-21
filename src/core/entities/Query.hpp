#pragma once

#include "core/entities/Errors.hpp"
#include "core/entities/Json.hpp"

#include <regex>
#include <string>

namespace metafs {

// MongoDB Query Language subset (see docs/spec/programming.md):
// { key: value } equality, { key: { $gt/$gte/$lt/$lte/$ne/$eq: v } },
// { key: { $exists: 0|1 } }, { key: { $regex: "...", $options: "i" } },
// { $and: [...] }, { $or: [...] }, { $not: {...} }, { $nor: [...] }.
// Unknown operators are rejected (see security plan §5).
class Query {
public:
    Query() = default;
    explicit Query(Json q) : q_(std::move(q)) {}

    static Query parse(const std::string& text);

    const Json& json() const { return q_; }

    bool matches(const Json& meta) const {
        return matchObject(q_, meta);
    }

    bool empty() const { return q_.isNull() || q_.size() == 0; }

private:
    static bool matchObject(const Json& q, const Json& meta);
    static bool matchCondition(const Json& cond, const Json& value);
    static bool matchOperator(const std::string& op, const Json& cond,
                              const Json& value);
    static bool equalValues(const Json& a, const Json& b);
    static int compareValues(const Json& a, const Json& b);
    static std::regex makeRegex(const std::string& pattern,
                                const std::string& options);

    Json q_;
};

} // namespace metafs
