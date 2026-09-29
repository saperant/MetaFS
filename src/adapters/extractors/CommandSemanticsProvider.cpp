#include "adapters/extractors/CommandSemanticsProvider.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include <sys/stat.h>

namespace metafs {
namespace extract {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::toupper(c); });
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

bool readFileFirstLine(const std::string& path, std::string& out) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    if (!std::getline(in, line)) return false;
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        line.pop_back();
    out = line;
    return true;
}

bool tryLocation(const std::string& base, const std::string& name,
                 std::string& out) {
    std::string path = base + "/" + name;
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return false;
    if (S_ISDIR(st.st_mode))
        return readFileFirstLine(path + "/key", out);
    return readFileFirstLine(path, out);
}

std::string configHome() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return std::string(xdg);
    const char* home = std::getenv("HOME");
    if (home && *home) return std::string(home) + "/.config";
    return "";
}

}  // namespace

CommandSemanticsProvider::CommandSemanticsProvider(
    std::string name, std::vector<std::string> mimePatterns,
    std::string command)
    : name_(lower(std::move(name))),
      mimePatterns_(std::move(mimePatterns)),
      command_(std::move(command)) {}

bool CommandSemanticsProvider::applies(const std::string& mime) const {
    return patternMatches(mimePatterns_, mime);
}

Json CommandSemanticsProvider::analyze(const uint8_t* data, size_t size,
                                       const std::string& mime) const {
    std::string tmp = "/tmp/metafs-sem-XXXXXX";
    std::vector<char> buf(tmp.begin(), tmp.end());
    buf.push_back('\0');
    int fd = mkstemp(buf.data());
    if (fd < 0) return Json();
    std::string contentFile(buf.data());
    size_t off = 0;
    while (off < size) {
        ssize_t written = ::write(fd, data + off, size - off);
        if (written <= 0) break;
        off += static_cast<size_t>(written);
    }
    ::close(fd);

    std::string cmd = command_;
    const std::string mimeKey = "%m";
    const std::string fileKey = "%f";
    const std::string credKey = "%k";
    size_t pos;
    while ((pos = cmd.find(mimeKey)) != std::string::npos)
        cmd.replace(pos, mimeKey.size(), shellQuote(mime));
    while ((pos = cmd.find(fileKey)) != std::string::npos)
        cmd.replace(pos, fileKey.size(), contentFile);
    if (cmd.find(credKey) != std::string::npos)
        cmd.replace(cmd.find(credKey), credKey.size(),
                    shellQuote(cloudCredentials(name_)));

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

    Json result;
    if (!Json::parse(text, result) || !result.isObject()) return Json();
    return result;
}

std::string cloudCredentials(const std::string& name) {
    std::string n = lower(name);
    std::string var = "METAFS_CLOUD_" + upper(n);
    const char* env = std::getenv(var.c_str());
    if (env && *env) return std::string(env);

    std::string out;
    std::string home = configHome();
    if (!home.empty() && tryLocation(home + "/metafs", n, out)) return out;
    if (tryLocation("/etc/metafs", n, out)) return out;
    return "";
}

std::shared_ptr<SemanticsProvider> semanticsProviderFromEnv() {
    const char* env = std::getenv("METAFS_SEMANTICS_CMD");
    if (!env || !*env) return nullptr;
    std::string spec(env);
    size_t colon = spec.find(':');
    if (colon == std::string::npos || colon == 0) return nullptr;
    std::string name = spec.substr(0, colon);
    std::string rest = spec.substr(colon + 1);
    size_t colon2 = rest.find(':');
    if (colon2 == std::string::npos || colon2 == 0 ||
        colon2 + 1 >= rest.size())
        return nullptr;
    std::string patterns = rest.substr(0, colon2);
    std::string command = rest.substr(colon2 + 1);
    if (name.empty() || command.empty()) return nullptr;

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
    if (mimes.empty()) return nullptr;
    return std::make_shared<CommandSemanticsProvider>(std::move(name),
                                                      std::move(mimes),
                                                      std::move(command));
}

}  // namespace extract
}  // namespace metafs
