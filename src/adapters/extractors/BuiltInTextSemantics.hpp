#pragma once

#include <cstdint>
#include <string>

#include "core/ports/extract/SemanticsProvider.hpp"

namespace metafs {
namespace extract {

// Built-in text semantics (spec semantics.md §2.1): pattern-based feeds
// (timings, quantities, entities, sentiments, topics) computed in-process
// for textual content. The result is merged under semantics.* by
// AccessService::itemAnalyze, e.g. semantics.timings / semantics.topics.
class BuiltInTextSemantics : public SemanticsProvider {
public:
    bool applies(const std::string& mime) const override;
    Json analyze(const uint8_t* data, size_t size,
                 const std::string& mime) const override;
};

}  // namespace extract
}  // namespace metafs
