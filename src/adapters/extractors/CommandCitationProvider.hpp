#pragma once
#include "core/ports/extract/CitationProvider.hpp"
#include <memory>
#include <string>

namespace metafs {
namespace extract {

// External-command citation provider (personas P3: researcher gap):
// runs an admin-configured command with the identifier as its single
// argument and parses its stdout as JSON, merged under citation.*.
// This is how DOI/arXiv/ISBN lookups plug in without a hard dependency —
// the admin points the command at a resolver CLI or curl wrapper.
//
// The command template may contain:
//   %i  the identifier, shell-quoted
//   %k  the resolved credentials file (same resolution as the
//       semantics provider: METAFS_CLOUD_CITE, then
//       $XDG_CONFIG_HOME/metafs/cite, then /etc/metafs/cite)
class CommandCitationProvider : public CitationProvider {
public:
    explicit CommandCitationProvider(std::string command);
    Json resolve(const std::string& identifier) const override;

private:
    std::string command_;
};

// Build from the METAFS_CITE_CMD environment variable (the command
// template). Returns nullptr when unset or empty.
std::shared_ptr<CitationProvider> citationProviderFromEnv();

}  // namespace extract
}  // namespace metafs
