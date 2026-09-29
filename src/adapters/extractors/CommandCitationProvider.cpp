#include "adapters/extractors/CommandCitationProvider.hpp"
#include "adapters/extractors/CommandSemanticsProvider.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace metafs {
namespace extract {
namespace {

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        out += c;
        if (c == '\'') out += "'\\''";
    }
    out += "'";
    return out;
}

}  // namespace

CommandCitationProvider::CommandCitationProvider(std::string command)
    : command_(std::move(command)) {}

Json CommandCitationProvider::resolve(const std::string& identifier) const {
    std::string cmd = command_;
    const std::string idKey = "%i";
    const std::string credKey = "%k";
    size_t pos;
    while ((pos = cmd.find(idKey)) != std::string::npos)
        cmd.replace(pos, idKey.size(), shellQuote(identifier));
    if (cmd.find(credKey) != std::string::npos)
        cmd.replace(cmd.find(credKey), credKey.size(),
                    shellQuote(cloudCredentials("cite")));

    std::string out = "(" + cmd + ") 2>/dev/null";
    FILE* pipe = popen(out.c_str(), "r");
    std::string text;
    if (pipe) {
        std::vector<char> chunk(64 * 1024);
        size_t got;
        while ((got = std::fread(chunk.data(), 1, chunk.size(), pipe)) > 0)
            text.append(chunk.data(), got);
        pclose(pipe);
    }

    Json result;
    if (!Json::parse(text, result) || !result.isObject()) return Json();
    return result;
}

std::shared_ptr<CitationProvider> citationProviderFromEnv() {
    const char* env = std::getenv("METAFS_CITE_CMD");
    if (!env || !*env) return nullptr;
    std::string command(env);
    if (command.empty()) return nullptr;
    return std::make_shared<CommandCitationProvider>(std::move(command));
}

}  // namespace extract
}  // namespace metafs
