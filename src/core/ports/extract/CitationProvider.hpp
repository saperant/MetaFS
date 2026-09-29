#pragma once
#include <cstdint>
#include <string>
#include "core/entities/Json.hpp"

namespace metafs {
namespace extract {

// Citation provider port (personas P3: researcher's DOI/arXiv/ISBN gap):
// resolves a bibliographic identifier to a citation record which is
// stored under citation.* metadata.
class CitationProvider {
public:
    virtual ~CitationProvider() = default;

    // Resolve an identifier (DOI, arXiv ID, ISBN, ...) to a JSON object
    // merged under citation.* (e.g. {"doi", "title", "authors", "year"}).
    // Returns null/empty when the identifier cannot be resolved.
    // Must not throw.
    virtual Json resolve(const std::string& identifier) const = 0;
};

}  // namespace extract
}  // namespace metafs
