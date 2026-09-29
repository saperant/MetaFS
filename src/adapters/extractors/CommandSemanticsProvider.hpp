#pragma once
#include "core/ports/extract/SemanticsProvider.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace extract {

// External-command semantics provider (personas P2 15): runs an
// admin-configured command per item and parses its stdout as JSON, which
// is merged under semantics.*. This is how faces/objects/sentiment cloud
// services plug in without a hard dependency — the admin points the
// command at a cloud CLI or wrapper script.
//
// The command template may contain:
//   %m  the item MIME type
//   %f  a path to a temp file with the item content
//   %k  the resolved credentials file for this provider (see below)
// Content is always available on stdin too.
//
// Credentials are resolved by cloudCredentials(name) in this order:
//   1. environment variable METAFS_CLOUD_<NAME> (value used as the key)
//   2. $XDG_CONFIG_HOME/metafs/<name> (default ~/.config/metafs/<name>)
//   3. /etc/metafs/<name>
// where <name> is the lowercase provider name. Each location may be a
// file (its first line is the key) or a directory containing a "key"
// file. Returns an empty string when no credentials are configured.
class CommandSemanticsProvider : public SemanticsProvider {
public:
    CommandSemanticsProvider(std::string name,
                             std::vector<std::string> mimePatterns,
                             std::string command);
    bool applies(const std::string& mime) const override;
    Json analyze(const uint8_t* data, size_t size,
                 const std::string& mime) const override;

private:
    std::string name_;
    std::vector<std::string> mimePatterns_;
    std::string command_;
};

// Build from the METAFS_SEMANTICS_CMD environment variable. Format:
//   <name>:<mime-pattern[,pattern...]>:<command>
// e.g. "vision:image/*:vision-cli --key %k %f".
// Returns nullptr when unset or malformed.
std::shared_ptr<SemanticsProvider> semanticsProviderFromEnv();

// Resolve cloud credentials for the given provider name (lowercase).
std::string cloudCredentials(const std::string& name);

}  // namespace extract
}  // namespace metafs
