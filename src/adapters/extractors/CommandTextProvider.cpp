#include "adapters/extractors/CommandTextProvider.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

namespace metafs {
namespace extract {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

bool patternMatches(const std::vector<std::string>& patterns,
                    const std::string& mime) {
    std::string m = lower(mime);
    for (const auto& pattern : patterns) {
        std::string p = lower(pattern);
        if (p == "*" || p == m) return true;
        if (p.size() >= 2 && p[p.size() - 1] == '*' &&
            p.compare(0, p.size() - 1, m, 0,
                      std::min(p.size() - 1, m.size())) == 0 &&
            m.size() >= p.size() - 1)
            return true;
    }
    return false;
}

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

CommandTextProvider::CommandTextProvider(std::vector<std::string> mimePatterns,
                                         std::string command)
    : mimePatterns_(std::move(mimePatterns)), command_(std::move(command)) {}

bool CommandTextProvider::applies(const std::string& mime) const {
    return patternMatches(mimePatterns_, mime);
}

std::string CommandTextProvider::text(const uint8_t* data, size_t size,
                                      const std::string& mime) const {
    std::string tmp = "/tmp/metafs-text-XXXXXX";
    std::vector<char> buf(tmp.begin(), tmp.end());
    buf.push_back('\0');
    int fd = mkstemp(buf.data());
    if (fd < 0) return "";
    std::string contentFile(buf.data());

    std::string cmd = command_;
    const std::string mimeKey = "%m";
    const std::string fileKey = "%f";
    size_t pos;
    while ((pos = cmd.find(mimeKey)) != std::string::npos)
        cmd.replace(pos, mimeKey.size(), shellQuote(mime));
    while ((pos = cmd.find(fileKey)) != std::string::npos)
        cmd.replace(pos, fileKey.size(), contentFile);

    size_t off = 0;
    while (off < size) {
        ssize_t written = ::write(fd, data + off, size - off);
        if (written <= 0) break;
        off += static_cast<size_t>(written);
    }
    ::close(fd);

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
    std::remove(contentFile.c_str());
    return text;
}

std::shared_ptr<TextProvider> textProviderFromEnv() {
    const char* env = std::getenv("METAFS_TEXT_CMD");
    if (!env || !*env) return nullptr;
    std::string spec(env);
    size_t colon = spec.find(':');
    if (colon == std::string::npos || colon == 0 ||
        colon + 1 >= spec.size())
        return nullptr;
    std::string patterns = spec.substr(0, colon);
    std::string command = spec.substr(colon + 1);
    std::vector<std::string> mimes;
    std::string cur;
    for (char c : patterns) {
        if (c == ',') {
            if (!cur.empty()) mimes.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) mimes.push_back(cur);
    if (mimes.empty() || command.empty()) return nullptr;
    return std::make_shared<CommandTextProvider>(std::move(mimes),
                                                 std::move(command));
}

}  // namespace extract
}  // namespace metafs
