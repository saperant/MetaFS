#include "adapters/cli/Cli.hpp"

#include "accessapi/TagViews.hpp"
#include "adapters/cli/DirWatcher.hpp"
#include "adapters/cli/SmartValues.hpp"
#include "core/entities/Errors.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace metafs {

namespace {

// Human-readable quota/usage value; negative means unlimited.
std::string formatQuota(int64_t bytes) {
    if (bytes < 0) return "unlimited";
    char buf[32];
    double v = static_cast<double>(bytes);
    if (bytes >= 1024LL * 1024 * 1024)
        std::snprintf(buf, sizeof(buf), "%.1fGB", v / (1024 * 1024 * 1024));
    else if (bytes >= 1024 * 1024)
        std::snprintf(buf, sizeof(buf), "%.1fMB", v / (1024 * 1024));
    else if (bytes >= 1024)
        std::snprintf(buf, sizeof(buf), "%.1fKB", v / 1024);
    else
        std::snprintf(buf, sizeof(buf), "%lldB",
                      static_cast<long long>(bytes));
    return buf;
}

std::vector<std::string> argsToVector(int argc, char** argv, int start) {
    std::vector<std::string> out;
    for (int i = start; i < argc; ++i) out.push_back(argv[i]);
    return out;
}

bool hasFlag(std::vector<std::string>& args, const std::string& flag) {
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (*it == flag) {
            args.erase(it);
            return true;
        }
    }
    return false;
}

// Dotted key paths of a metadata object (for `meta --keys`): nested
// objects become "a.b.c" paths, arrays and scalars are leaves.
void flattenKeys(const Json& j, const std::string& prefix,
                 std::vector<std::string>& out) {
    if (!j.isObject()) {
        if (!prefix.empty()) out.push_back(prefix);
        return;
    }
    for (const auto& kv : j.object()) {
        std::string k = prefix.empty() ? kv.first : prefix + "." + kv.first;
        if (kv.second.isObject() && kv.second.size() > 0)
            flattenKeys(kv.second, k, out);
        else
            out.push_back(k);
    }
}

std::string optValue(std::vector<std::string>& args, const std::string& name,
                     const std::string& dflt = "") {
    std::string prefix = name + "=";
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (*it == name && std::next(it) != args.end()) {
            std::string v = *std::next(it);
            args.erase(it, std::next(it, 2));
            return v;
        }
        if (it->rfind(prefix, 0) == 0) {
            std::string v = it->substr(prefix.size());
            args.erase(it);
            return v;
        }
    }
    return dflt;
}

// Keys whose values are dates (epoch seconds), mirroring SmartValues.cpp
bool isDateKey(const std::string& key) {
    static const std::string time = "time";
    static const std::string date = "date";
    if (key.size() >= time.size() &&
        key.compare(key.size() - time.size(), time.size(), time) == 0)
        return true;
    if (key.size() >= date.size() &&
        key.compare(key.size() - date.size(), date.size(), date) == 0)
        return true;
    return false;
}

std::string formatSize(int64_t bytes) {
    char buf[64];
    if (bytes < 1024)
        std::snprintf(buf, sizeof(buf), "%lld bytes",
                      static_cast<long long>(bytes));
    else if (bytes < 1024 * 1024)
        std::snprintf(buf, sizeof(buf), "%.2f KB",
                      static_cast<double>(bytes) / 1024);
    else if (bytes < 1024LL * 1024 * 1024)
        std::snprintf(buf, sizeof(buf), "%.2f MB",
                      static_cast<double>(bytes) / (1024 * 1024));
    else
        std::snprintf(buf, sizeof(buf), "%.2f GB",
                      static_cast<double>(bytes) / (1024 * 1024 * 1024));
    return buf;
}

// "NAME=John Doe" style meta patches from --key=value arguments
Json metaPatchFromArgs(const std::vector<std::string>& metaArgs) {
    Json patch = Json::makeObject();
    for (const auto& arg : metaArgs) {
        if (arg.rfind("--", 0) != 0) continue;
        std::string kv = arg.substr(2);
        auto eq = kv.find('=');
        std::string key = eq == std::string::npos ? kv : kv.substr(0, eq);
        if (eq == std::string::npos) continue;
        std::string value = kv.substr(eq + 1);
        // --key[]=v1,v2: set an array (spec: mmeta --tags[]=red,blue)
        if (key.size() >= 2 &&
            key.compare(key.size() - 2, 2, "[]") == 0) {
            std::string base = key.substr(0, key.size() - 2);
            Json arr = Json::makeArray();
            std::stringstream ss(value);
            std::string cur;
            while (std::getline(ss, cur, ',')) {
                if (isDateKey(base))
                    arr.push(parseSmartDateValue(cur));
                else
                    arr.push(parseSmartValue(cur));
            }
            patch.setPath(base, arr);
            continue;
        }
        // == : verbatim, no smart value parsing (spec 3.2.4)
        if (!value.empty() && value[0] == '=') {
            patch.setPath(key, value.substr(1));
            continue;
        }
        // date-typed keys (*time/*date) parse smart dates (mmeta --otime)
        if (isDateKey(key)) {
            patch.setPath(key, parseSmartDateValue(value));
        } else {
            patch.setPath(key, parseSmartValue(value));
        }
    }
    return patch;
}

} // namespace

void Cli::usage() {
    std::cout
        << "mfs - MetaFS command line tool (version " << METAFS_VERSION
        << ")\n\n"
           "usage: mfs [--volume vol] [--remote host:port] [--token tok] "
           "<command> [args]\n\n"
           "With a single existing volume, --volume is optional. Every\n"
           "command that takes an item accepts a uid, a name in the\n"
           "volume root, or a path (real, .tags/..., or a view path)\n"
           "interchangeably.\n\n"
           "commands:\n"
           "  volume create|list|drop|info <name>   manage volumes (metafs);\n"
           "    drop asks for confirmation (--yes to skip)\n"
           "  volume grant|revoke <name> <user> [--rw] sharing grants\n"
           "  volume grants <name>                  list sharing grants\n"
           "  volume index <name> <key>             index a metadata key\n"
           "  volume unindex <name> <key>           drop a key index\n"
           "  volume indexes <name>                 list key indexes\n"
           "  search save|rm|list|run <name> [query]  saved searches\n"
           "  analyze <uid>                          run semantics analysis\n"
           "  cite <uid> <doi|arxiv|isbn>           resolve citation metadata\n"
           "  export <uid>... [--format bibtex|csl]  export citations (BibTeX\n"
           "    imports straight into Zotero; csl is CSL JSON)\n"
           "  ls [-l|-a|-j|-o fmt] [parent-uid|name...]  list items (mls);\n"
           "    names list particular items: mls -l AA.txt\n"
           "  find <term|key:term>... [-l|-j] [--all] search, terms ANDed (mfind);\n"
           "    --all searches every volume\n"
           "    -H key: display a histogram; -e|-ei <regex> match the name\n"
           "    location:City|city=X,dist=200km|lat=..,long=..  geo search\n"
           "  meta --key=val ... <uid>              set metadata (mmeta)\n"
           "  meta --key[]=v1,v2 ... <uid>          set an array (e.g. tags)\n"
           "  meta --key ... <uid>                  show key\n"
           "  meta --key= ... <uid>                 remove key\n"
           "  meta --keys[=prefix] <uid>            list key paths\n"
           "  meta --expect-version=N ... <uid>     fail on version mismatch\n"
           "  relate <uid> <uid>...                 link items symmetrically\n"
           "  unrelate <uid> <uid>...               remove links\n"
           "  related <uid> [-l|-j]                 list related items\n"
           "  collect <uid> <uid>...                append items to an\n"
           "    ordered collection (the \"list\" key)\n"
           "  uncollect <uid> <uid>...                remove items from a\n"
           "    collection\n"
           "  collection <uid> [-l|-j]               list members in order\n"
           "    (with total audio.duration when present)\n"
           "  tag +tag|-tag|=t1,t2 <uid>            manage tags (mtag)\n"
           "  put <src-path> [name] [--parent <uid>] import a file into the "
           "volume\n"           "  put -r <dir> [--parent <uid>]       import a directory tree "
           "(mtime preserved)\n"
           "  sync -r <dir> [--parent <uid>] [--delete]\n"
           "  sync -r --watch <dir> [...]           keep tree in sync\n"
           "                                       delta-sync a directory tree "
           "(skips unchanged, optional remote deletion)\n"
           "  get <uid> <dst-path>                  export content\n"
           "  get -r <uid> <dst-dir>                export a folder tree "
           "(mtime restored)\n"
           "  rm <uid>                              move to trash (mrm)\n"
           "  trash                                 list trash (mrm -t)\n"
           "  undelete <uid>                        restore (murm)\n"
           "  purge <uid>                           purge entirely\n"
           "  cp <uid> <new-name> [--parent <uid>] copy item (mcp)\n"
           "  dup                                   list duplicates (mdup)\n"
           "  versions <uid>                         list revision chain\n"
           "  mkdir <name> [--parent <uid>]         create folder\n"
           "  fsck [data|metadata|hash|orphan]      check volume (mfsck)\n"
           "  fsinfo                                volume info (mfsinfo)\n"
           "  extract <uid>... | --all              re-run metadata extractors\n"           "  marc c|a|t|x <archive> <uid>...        archive backup (see\n"
           "    +v verbose, +z compression)\n"
           "  trigger [handler] [event] [uid]       list or fire triggers\n"
           "  thumb <uid> <dst-path>                export thumbnail PNG\n"
           "  thumb --regenerate <uid>... | --all    re-generate thumbnails\n"
           "  hist <key> [range] [buckets]          histogram (mfind -H)\n"        "  agg <pipeline-json|@file>              aggregation pipeline\n"
           "  login <username>                     authenticate (network)\n"
           "  users register <user> <secret> [--admin] create a user (network)\n"
           "  busy format                           empty the volume (metabusy)\n"
           "  quota [<user>] [--set <size>|unlimited] per-user usage and quota\n"
           "  version                               print the build version\n";
}

int Cli::cmdVersion() {
    std::cout << "mfs " << METAFS_VERSION << "\n";
    return 0;
}

void Cli::pickDefaultVolume() {
    Json vols = api_->volumesList();
    if (vols.size() == 1) {
        volume_ = vols.array()[0].get("name").asString();
        return;
    }
    if (vols.size() == 0)
        throw Error(Errc::NoVolume,
                    "no volumes; create one with `mfs volume create <name>`");
    std::string names;
    for (const auto& v : vols.array()) {
        if (!names.empty()) names += ", ";
        names += v.get("name").asString();
    }
    throw Error(Errc::NoVolume,
                "several volumes exist (" + names +
                    "); pick one with --volume");
}

std::string Cli::resolveUid(const std::string& arg) {
    if (arg == "0") return arg;
    try {
        api_->itemMeta(volume_, arg);
        return arg;  // already a uid
    } catch (const Error&) {
    }
    views::TagViews views(volume_);
    views::Resolved r = views.resolve(*api_, arg);
    if (r.uid.empty() || r.isDir)
        throw Error(Errc::Invalid, arg + " is not a file");
    return r.uid;
}

std::string Cli::resolveItemUid(const std::string& arg) {
    if (arg == "0") return arg;
    try {
        api_->itemMeta(volume_, arg);
        return arg;  // already a uid
    } catch (const Error&) {
    }
    views::TagViews views(volume_);
    views::Resolved r = views.resolve(*api_, arg);
    if (r.virtualEntry || r.uid.empty())
        throw Error(Errc::Invalid, arg + " is not a real item");
    return r.uid;
}

void Cli::resolveUids(std::vector<std::string>& args) {
    for (auto& a : args) a = resolveItemUid(a);
}

int Cli::run(int argc, char** argv) {
    std::vector<std::string> args = argsToVector(argc, argv, 1);
    volume_ = optValue(args, "--volume");
    std::string remote = optValue(args, "--remote");
    token_ = optValue(args, "--token");
    (void)remote;
    if (args.empty()) {
        usage();
        return 1;
    }
    std::string cmd = args.front();
    args.erase(args.begin());
    // Auto-volume: commands that operate on items work without
    // --volume when there is exactly one volume (the common
    // single-volume alpha setup). Volume management, version, and the
    // network auth commands never auto-pick — in network mode a probe
    // before `login` would fail with "authentication required".
    if (volume_.empty() && cmd != "volume" && cmd != "version" &&
        cmd != "help" && cmd != "login" && cmd != "users")
        pickDefaultVolume();
    try {
        if (cmd == "volume") {
            std::vector<std::vector<char>> storage;
            std::vector<char*> cargs;
            for (auto& a : args) {
                storage.push_back({});
                storage.back().assign(a.begin(), a.end());
                storage.back().push_back('\0');
                cargs.push_back(storage.back().data());
            }
            return cmdVolume(static_cast<int>(cargs.size()), cargs.data());
        }
        std::vector<std::vector<char>> storage;
        std::vector<char*> cargs;
        for (auto& a : args) {
            storage.push_back({});
            storage.back().assign(a.begin(), a.end());
            storage.back().push_back('\0');
            cargs.push_back(storage.back().data());
        }
        if (cmd == "ls") return cmdLs(static_cast<int>(cargs.size()),
                                      cargs.data());
        if (cmd == "find") return cmdFind(static_cast<int>(cargs.size()),
                                          cargs.data());
        if (cmd == "meta") return cmdMeta(static_cast<int>(cargs.size()),
                                         cargs.data());
        if (cmd == "tag") return cmdTag(static_cast<int>(cargs.size()),
                                        cargs.data());
        if (cmd == "put") return cmdPut(static_cast<int>(cargs.size()),
                                        cargs.data());
        if (cmd == "get") return cmdGet(static_cast<int>(cargs.size()),
                                        cargs.data());
        if (cmd == "sync") return cmdSync(static_cast<int>(cargs.size()),
                                          cargs.data());
        if (cmd == "rm") return cmdRm(static_cast<int>(cargs.size()),
                                     cargs.data());
        if (cmd == "trash") return cmdTrash(static_cast<int>(cargs.size()),
                                            cargs.data());
        if (cmd == "undelete")
            return cmdUndelete(static_cast<int>(cargs.size()), cargs.data());
        if (cmd == "purge") return cmdPurge(static_cast<int>(cargs.size()),
                                           cargs.data());
        if (cmd == "cp") return cmdCp(static_cast<int>(cargs.size()),
                                      cargs.data());
        if (cmd == "dup") return cmdDup(static_cast<int>(cargs.size()),
                                        cargs.data());
        if (cmd == "versions")
            return cmdVersions(static_cast<int>(cargs.size()),
                               cargs.data());
        if (cmd == "relate") return cmdRelate(static_cast<int>(cargs.size()),
                                              cargs.data());
        if (cmd == "unrelate")
            return cmdUnrelate(static_cast<int>(cargs.size()),
                               cargs.data());
        if (cmd == "related") return cmdRelated(static_cast<int>(cargs.size()),
                                                cargs.data());
        if (cmd == "collect")
            return cmdCollect(static_cast<int>(cargs.size()),
                              cargs.data());
        if (cmd == "uncollect")
            return cmdUncollect(static_cast<int>(cargs.size()),
                                cargs.data());
        if (cmd == "collection")
            return cmdCollection(static_cast<int>(cargs.size()),
                                 cargs.data());
        if (cmd == "mkdir") return cmdMkdir(static_cast<int>(cargs.size()),
                                            cargs.data());
        if (cmd == "fsck") return cmdFsck(static_cast<int>(cargs.size()),
                                          cargs.data());
        if (cmd == "fsinfo") return cmdFsinfo(static_cast<int>(cargs.size()),
                                              cargs.data());
        if (cmd == "extract") return cmdExtract(static_cast<int>(cargs.size()),
                                                cargs.data());
        if (cmd == "thumb") return cmdThumb(static_cast<int>(cargs.size()),
                                           cargs.data());
        if (cmd == "trigger") return cmdTrigger(static_cast<int>(cargs.size()),
                                                cargs.data());
        if (cmd == "marc") return cmdMarc(static_cast<int>(cargs.size()),
                                          cargs.data());
        if (cmd == "hist") return cmdHist(static_cast<int>(cargs.size()),
                                         cargs.data());
        if (cmd == "agg") return cmdAgg(static_cast<int>(cargs.size()),
                                        cargs.data());
        if (cmd == "analyze") return cmdAnalyze(static_cast<int>(cargs.size()),
                                               cargs.data());
        if (cmd == "cite") return cmdCite(static_cast<int>(cargs.size()),
                                         cargs.data());
        if (cmd == "export") return cmdExport(static_cast<int>(cargs.size()),
                                              cargs.data());
        if (cmd == "search") return cmdSearch(static_cast<int>(cargs.size()),
                                             cargs.data());
        if (cmd == "login") return cmdLogin(static_cast<int>(cargs.size()),
                                           cargs.data());
        if (cmd == "users") return cmdUsers(static_cast<int>(cargs.size()),
                                            cargs.data());
        if (cmd == "busy") return cmdBusy(static_cast<int>(cargs.size()),
                                          cargs.data());
        if (cmd == "quota") return cmdQuota(static_cast<int>(cargs.size()),
                                            cargs.data());
        if (cmd == "version") return cmdVersion();
    } catch (const Error& e) {
        std::cerr << "mfs: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "mfs: " << e.what() << "\n";
        return 1;
    }
    usage();
    return 1;
}

int Cli::cmdVolume(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        Json vols = api_->volumesList();
        for (const auto& v : vols.array())
            std::cout << "<" << v.get("name").asString() << "> uid="
                      << v.get("uid").asString() << "\n";
        return 0;
    }
    std::string sub = args[0];
    args.erase(args.begin());
    if (sub == "list") {
        Json vols = api_->volumesList();
        for (const auto& v : vols.array())
            std::cout << "<" << v.get("name").asString() << "> uid="
                      << v.get("uid").asString() << "\n";
        return 0;
    }
    if (sub == "create") {
        if (args.empty()) {
            std::cerr << "volume create <name>\n";
            return 1;
        }
        Json v = api_->volumeCreate(args[0]);
        std::cout << "volume <" << v.get("name").asString()
                  << "> created, uid=" << v.get("uid").asString() << "\n";
        return 0;
    }
    if (sub == "drop") {
        if (args.empty()) {
            std::cerr << "volume drop <name> [--yes]\n";
            return 1;
        }
        // Dropping a volume deletes all its items and content with no
        // way back: confirm on a terminal, require --yes in scripts
        // and pipes.
        bool confirmed = hasFlag(args, "--yes") || hasFlag(args, "-y");
        if (!confirmed) {
            int64_t items = -1;
            try {
                Json info = api_->volumeInfo(args[0]);
                items = info.get("items").asInt(-1);
            } catch (const Error&) {
            }
            if (::isatty(0)) {
                std::cout << "volume drop <" << args[0] << ">"
                          << (items > 0
                                  ? " (" + std::to_string(items) +
                                        " items)"
                                  : "")
                          << " deletes all items and content."
                             " Continue? [y/N] ";
                std::cout.flush();
                std::string answer;
                std::getline(std::cin, answer);
                confirmed = (answer == "y" || answer == "Y" ||
                             answer == "yes");
            }
            if (!confirmed) {
                std::cerr << "mfs: volume drop aborted"
                             " (pass --yes to skip the prompt)\n";
                return 1;
            }
        }
        api_->volumeDrop(args[0]);
        std::cout << "volume <" << args[0] << "> dropped\n";
        return 0;
    }
    if (sub == "info") {
        if (args.empty()) {
            std::cerr << "volume info <name>\n";
            return 1;
        }
        Json info = api_->volumeInfo(args[0]);
        std::cout << info.dumpPretty();
        return 0;
    }
    if (sub == "grant") {
        if (args.size() < 2) {
            std::cerr << "volume grant <name> <user> [--rw]\n";
            return 1;
        }
        bool readWrite = hasFlag(args, "--rw");
        Json g = api_->volumeGrantAdd(args[0], args[1], readWrite);
        std::cout << "granted " << (readWrite ? "read-write" : "read")
                  << " on <" << g.get("volume").asString() << "> to "
                  << g.get("user").asString() << "\n";
        return 0;
    }
    if (sub == "revoke") {
        if (args.size() < 2) {
            std::cerr << "volume revoke <name> <user>\n";
            return 1;
        }
        bool ok = api_->volumeGrantRevoke(args[0], args[1]);
        if (!ok) {
            std::cerr << "no grant for " << args[1] << " on <" << args[0]
                      << ">\n";
            return 1;
        }
        std::cout << "revoked <" << args[0] << "> from " << args[1] << "\n";
        return 0;
    }
    if (sub == "grants") {
        if (args.empty()) {
            std::cerr << "volume grants <name>\n";
            return 1;
        }
        Json grants = api_->volumeGrants(args[0]);
        for (const auto& g : grants.array())
            std::cout << g.get("user").asString() << " "
                      << (g.get("read_write").asBool(false) ? "read-write"
                                                            : "read")
                      << "\n";
        return 0;
    }
    usage();
    return 1;
}

void Cli::printItem(const Json& meta, bool longListing, bool json,
                    const std::string& format) {
    if (json) {
        std::cout << meta.dumpPretty();
        return;
    }
    if (!format.empty()) {
        std::string out = format;
        size_t pos;
        while ((pos = out.find("${")) != std::string::npos) {
            size_t end = out.find('}', pos);
            if (end == std::string::npos) break;
            std::string key = out.substr(pos + 2, end - pos - 2);
            Json v = meta.getPath(key);
            std::string replacement =
                v.isString() ? v.asString()
                             : (v.isNumber() ? Json::numberToString(v.asNumber())
                                             : std::string(""));
            out.replace(pos, end - pos + 1, replacement);
        }
        std::cout << out << "\n";
        return;
    }
    if (longListing) {
        std::cout << meta.get("name").asString("") << "\n";
        for (const auto& kv : meta.object()) {
            if (kv.first == "uid") continue;
            std::cout << "  " << kv.first << ": ";
            if (kv.second.isString()) {
                std::cout << kv.second.asString();
            } else if (kv.second.isNumber()) {
                if (kv.first.find("time") != std::string::npos)
                    std::cout << formatEpoch(kv.second.asNumber());
                else
                    std::cout << Json::numberToString(kv.second.asNumber());
            } else {
                std::cout << kv.second.dump();
            }
            std::cout << "\n";
        }
        return;
    }
    std::cout << meta.get("name").asString("") << "\n";
}

void Cli::printItems(const Json& items, bool longListing, bool json,
                     const std::string& format) {
    if (json) {
        // Output as a proper JSON array
        Json arr = Json::makeArray();
        for (const auto& item : items.array())
            arr.push(item);
        std::cout << arr.dumpPretty();
        return;
    }
    for (const auto& item : items.array())
        printItem(item, longListing, json, format);
}

int Cli::cmdLs(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool longListing = hasFlag(args, "-l");
    bool json = hasFlag(args, "-j");
    // mls -la: list all details — same listing, more detail
    if (hasFlag(args, "-a")) longListing = true;
    std::string format = optValue(args, "-o");
    std::string parent = "0";
    std::vector<std::string> names;
    // A path argument (contains '/', or the reserved .tags) resolves
    // through the shared tag-view component (US-20): the real tree,
    // the .tags tree, and the configured view paths.
    if (!args.empty() && (args[0].find('/') != std::string::npos ||
                          args[0].rfind(".tags", 0) == 0)) {
        return cmdLsPath(args[0], longListing, json, format);
    }
    if (!args.empty()) {
        // First positional is a parent uid ("0" or an existing item);
        // anything else is an item name (mls -l AA.txt lists particular
        // items in the current folder)
        bool isUid = args[0] == "0";
        if (!isUid) {
            try {
                api_->itemMeta(volume_, args[0]);
                isUid = true;
            } catch (const Error&) {
            }
        }
        if (isUid) {
            parent = args[0];
            names.assign(args.begin() + 1, args.end());
        } else {
            names = args;
        }
    }
    Json items = api_->itemList(volume_, parent);
    if (!names.empty()) {
        Json filtered = Json::makeArray();
        for (const auto& item : items.array())
            if (std::find(names.begin(), names.end(),
                          item.get("name").asString()) != names.end())
                filtered.push(item);
        items = filtered;
    }
    // A single-component view path (no slash, e.g. a configured view
    // root like "Projects") matched no real item: resolve it as a
    // path before falling back to the historical empty listing.
    if (items.size() == 0 && !names.empty()) {
        views::TagViews probe(volume_);
        try {
            probe.resolve(*api_, args[0]);
            return cmdLsPath(args[0], longListing, json, format);
        } catch (const Error&) {
        }
    }
    printItems(items, longListing, json, format);
    // the volume root also shows the virtual tag-view entries (the
    // .tags tree and the view paths); -j/-l keep the pure item list
    if (parent == "0" && names.empty() && !json && !longListing) {
        views::TagViews views(volume_);
        for (const auto& name : views.dirEntries(*api_, "/")) {
            bool real = false;
            for (const auto& item : items.array())
                if (item.get("name").asString() == name) real = true;
            if (!real) std::cout << name << "\n";
        }
    }
    return 0;
}

int Cli::cmdLsPath(const std::string& path, bool longListing, bool json,
                   const std::string& format) {
    views::TagViews views(volume_);
    views::Resolved r;
    try {
        r = views.resolve(*api_, path);
    } catch (const Error& e) {
        std::cerr << "ls: " << e.what() << "\n";
        return 1;
    }
    if (!r.isDir) {
        Json arr = Json::makeArray();
        arr.push(r.meta);
        printItems(arr, longListing, json, format);
        return 0;
    }
    std::vector<std::string> names = views.dirEntries(*api_, path);
    if (json) {
        Json arr = Json::makeArray();
        for (const auto& n : names) arr.push(n);
        std::cout << arr.dumpPretty() << "\n";
        return 0;
    }
    for (const auto& n : names) std::cout << n << "\n";
    return 0;
}

int Cli::cmdFind(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool longListing = hasFlag(args, "-l");
    bool json = hasFlag(args, "-j");
    bool allVolumes = hasFlag(args, "--all");
    std::string format = optValue(args, "-o");
    // mfind -H key: display a histogram instead of the hits
    if (hasFlag(args, "-H")) return printHistogram(args);
    // mfind -e term / -ei term: regular expression (optionally
    // case-insensitive) over the item name
    bool regexCI = hasFlag(args, "-ei");
    bool regex = hasFlag(args, "-e") || regexCI;
    if (regex) {
        if (args.empty()) {
            std::cerr << "find -e <regex>\n";
            return 1;
        }
        args[0] = "/" + args[0] + "/" + (regexCI ? "i" : "");
    }
    if (args.empty()) {
        std::cerr << "find <term|key:term> [term...] [--all]\n";
        return 1;
    }
    // multiple terms are combined with AND (spec 3.2.2); fts: terms are
    // intersected with the metadata results
    std::vector<std::string> ftsTerms;
    Json query = termsToQuery(args, ftsTerms);
    if (query.isNull() && ftsTerms.empty()) return 0;

    // search one volume, or fan out across all of them (--all, personas
    // P2: multi-volume find). Hits are annotated with their volume.
    std::vector<std::string> volumes;
    if (allVolumes) {
        Json vols = api_->volumesList();
        for (const auto& v : vols.array())
            volumes.push_back(v.get("name").asString());
    } else {
        volumes.push_back(volume_);
    }

    Json hits = Json::makeArray();
    std::map<std::string, Json> hitsByVol;
    for (const auto& vol : volumes) {
        Json volHits;
        if (!query.isNull()) {
            try {
                volHits = api_->itemFind(vol, query, "", false, 0, -1);
            } catch (const Error&) {
                if (!allVolumes) throw;
                continue;  // --all skips volumes the user cannot access
            }
        } else {
            // fts-only search
            try {
                volHits = api_->itemFullTextSearch(vol, ftsTerms[0]);
            } catch (const Error&) {
                if (!allVolumes) throw;
                continue;
            }
        }
        if (!ftsTerms.empty()) {
            // intersect with full text results for each term
            for (const auto& term : ftsTerms) {
                Json ftsHits = api_->itemFullTextSearch(vol, term);
                std::set<std::string> keep;
                for (const auto& h : ftsHits.array())
                    keep.insert(h.get("uid").asString());
                Json kept = Json::makeArray();
                for (const auto& h : volHits.array())
                    if (keep.count(h.get("uid").asString()) > 0)
                        kept.push(h);
                volHits = kept;
            }
        }
        hitsByVol[vol] = volHits;
        for (auto h : volHits.array()) {
            if (allVolumes) h.set("volume", vol);
            hits.push(h);
        }
    }
    if (!ftsTerms.empty()) {
        printItems(hits, longListing, json, format);
        return 0;
    }
    if (hits.size() == 0 && query.isObject() && query.contains("name") &&
        query.get("name").isString()) {
        // single bare term, no name match: fall back to full text search
        // like upstream mfind does by default (per volume for --all)
        Json ftsAll = Json::makeArray();
        for (const auto& kv : hitsByVol) {
            try {
                Json ftsHits = api_->itemFullTextSearch(
                    kv.first, query.get("name").asString());
                for (const auto& h : ftsHits.array()) ftsAll.push(h);
            } catch (const Error&) {
                if (!allVolumes) throw;
            }
        }
        printItems(ftsAll, longListing, json, format);
        return 0;
    }
    printItems(hits, longListing, json, format);
    return 0;
}

int Cli::cmdMeta(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool longListing = hasFlag(args, "-l");
    bool json = hasFlag(args, "-j");
    // optimistic concurrency (milestone 7): --expect-version=N fails with
    // "conflict" when the item's version is not exactly N
    int64_t expectVersion = 0;
    {
        std::string v = optValue(args, "--expect-version");
        if (!v.empty()) {
            try {
                expectVersion = std::stoll(v);
            } catch (const std::exception&) {
                std::cerr << "meta: invalid --expect-version: " << v << "\n";
                return 1;
            }
            if (expectVersion <= 0) {
                std::cerr << "meta: --expect-version must be positive\n";
                return 1;
            }
        }
    }
    std::string uid;
    std::vector<std::string> metaArgs;
    // `meta --keys[=prefix] <item>`: list the item's key paths so the
    // user can see what --key= accepts (key completion)
    bool listKeys = false;
    std::string keyPrefix;
    for (auto it = args.begin(); it != args.end();) {
        if (*it == "--keys") {
            listKeys = true;
            it = args.erase(it);
        } else if (it->rfind("--keys=", 0) == 0) {
            listKeys = true;
            keyPrefix = it->substr(7);
            it = args.erase(it);
        } else if (it->rfind("--", 0) == 0) {
            metaArgs.push_back(*it);
            ++it;
        } else {
            uid = *it;
            ++it;
        }
    }
    if (!uid.empty()) uid = resolveItemUid(uid);
    if (uid.empty()) {
        std::cerr << "meta [--key=val ...] <uid>\n";
        return 1;
    }
    if (listKeys) {
        Json meta = api_->itemMeta(volume_, uid);
        std::vector<std::string> keys;
        flattenKeys(meta, "", keys);
        std::sort(keys.begin(), keys.end());
        for (const auto& k : keys) {
            if (!keyPrefix.empty() && k.rfind(keyPrefix, 0) != 0) continue;
            std::cout << k << "\n";
        }
        return 0;
    }
    Json patch = metaPatchFromArgs(metaArgs);
    std::vector<std::string> removeKeys;
    for (const auto& a : metaArgs) {
        std::string kv = a.substr(2);
        auto eq = kv.find('=');
        if (eq != std::string::npos && eq + 1 == kv.size())
            removeKeys.push_back(kv.substr(0, eq));
    }
    bool hasPatch = patch.size() > 0 || !removeKeys.empty();
    if (hasPatch) {
        Json meta =
            api_->itemMetaSet(volume_, uid, patch, removeKeys, expectVersion);
        printItem(meta, longListing || !removeKeys.empty(), json, "");
        return 0;
    }
    // display mode: --key shows a single key
    std::string showKey;
    for (const auto& a : metaArgs) {
        std::string kv = a.substr(2);
        if (kv.find('=') == std::string::npos) showKey = kv;
    }
    Json meta = api_->itemMeta(volume_, uid);
    if (!showKey.empty()) {
        Json v = meta.getPath(showKey);
        std::cout << (v.isString() ? v.asString() : v.dump()) << "\n";
        return 0;
    }
    printItem(meta, longListing, json, "");
    return 0;
}

int Cli::cmdTag(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "tag +tag|-tag|=t1,t2 <uid>\n";
        return 1;
    }
    std::string op = args[0];
    std::string uid;
    if (args.size() > 1) {
        uid = args[1];
    } else if (op.empty() || (op[0] != '+' && op[0] != '-' && op[0] != '=')) {
        // `mfs tag <item>`: list the tags (spec 3.2.3: mtag <uid>)
        uid = op;
        op.clear();
    }
    if (uid.empty()) {
        std::cerr << "tag <op> <uid>\n";
        return 1;
    }
    // folders are items with metadata: directories are taggable too
    uid = resolveItemUid(uid);
    Json meta = api_->itemMeta(volume_, uid);
    Json tags = meta.get("tags");
    std::vector<std::string> current;
    if (tags.isArray())
        for (const auto& t : tags.array()) current.push_back(t.asString());
    if (!op.empty() && (op[0] == '+' || op[0] == '-' || op[0] == '=')) {
        std::string list = op.substr(1);
        std::vector<std::string> items;
        std::string cur;
        std::stringstream ss(list);
        while (std::getline(ss, cur, ',')) items.push_back(cur);
        if (op[0] == '+') {
            for (const auto& t : items)
                if (std::find(current.begin(), current.end(), t) ==
                    current.end())
                    current.push_back(t);
        } else if (op[0] == '-') {
            for (const auto& t : items)
                current.erase(std::remove(current.begin(), current.end(), t),
                              current.end());
        } else {
            current = items;
        }
        Json patch = Json::makeObject();
        Json arr = Json::makeArray();
        for (const auto& t : current) arr.push(t);
        std::vector<std::string> removeKeys;
        if (arr.size() > 0)
            patch.set("tags", arr);
        else
            removeKeys.push_back("tags");  // `mtag -tag` / `mtag =`
        Json updated = api_->itemMetaSet(volume_, uid, patch, removeKeys, 0);
        std::cout << "tags:";
        Json newTags = updated.get("tags");
        if (newTags.isArray())
            for (const auto& t : newTags.array())
                std::cout << " " << t.asString();
        std::cout << "\n";
        return 0;
    }
    std::cout << "tags:";
    if (tags.isArray())
        for (const auto& t : tags.array()) std::cout << " " << t.asString();
    std::cout << "\n";
    return 0;
}

int Cli::cmdPut(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (hasFlag(args, "-r")) {
        if (args.empty()) {
            std::cerr << "put -r <dir> [--parent <uid>]\n";
            return 1;
        }
        { std::string parent = optValue(args, "--parent", "0");
          if (parent != "0") parent = resolveItemUid(parent);
          return cmdPutRecursive(args[0], parent); }
    }
    if (args.empty()) {
        std::cerr << "put <src-path> [name] [--parent <uid>] "
                     "[--on-conflict=replace|rename|skip]\n";
        return 1;
    }
    std::string onConflict = optValue(args, "--on-conflict", "replace");
    if (onConflict != "replace" && onConflict != "rename" &&
        onConflict != "skip") {
        std::cerr << "--on-conflict must be replace, rename or skip\n";
        return 1;
    }
    std::string src = args[0];
    std::string name =
        args.size() > 1 ? args[1] : src.substr(src.rfind('/') + 1);
    std::string parent = optValue(args, "--parent", "0");
    if (parent == "0" && args.size() > 2 && args[2].rfind("--", 0) != 0) {
        parent = args[2];
    }
    if (parent != "0") parent = resolveItemUid(parent);
    // duplicate-name handling: an existing item with the same name in the
    // same parent would otherwise be superseded silently. Interactive
    // callers get a merge prompt; scripts pass --on-conflict explicitly.
    bool exists = false;
    int64_t oldVersion = 0;
    std::string oldUid;
    Json existingItems = api_->itemList(volume_, parent);
    for (const auto& it : existingItems.array()) {
        if (it.get("name").asString() == name &&
            it.get("type").asString() != "folder") {
            exists = true;
            oldUid = it.get("uid").asString();
            oldVersion = it.get("version").asInt(0);
        }
    }
    if (exists && onConflict == "replace" && ::isatty(0)) {
        std::cout << name << " already exists in this folder (uid=" << oldUid
                  << ", version=" << oldVersion << ").\n";
        std::cout << "[r]eplace (version chain), re[n]ame, [s]kip, [q]uit? ";
        std::cout.flush();
        std::string choice;
        std::getline(std::cin, choice);
        if (!choice.empty()) {
            char c = static_cast<char>(std::tolower(
                static_cast<unsigned char>(choice[0])));
            if (c == 'n') onConflict = "rename";
            else if (c == 's') onConflict = "skip";
            else if (c == 'q') return 1;
        }
    }
    if (exists && onConflict == "skip") {
        std::cout << "skipped " << name << " (exists, uid=" << oldUid
                  << ")\n";
        return 0;
    }
    if (exists && onConflict == "rename") {
        std::string base = name;
        std::string ext;
        size_t dot = name.rfind('.');
        if (dot != std::string::npos && dot > 0) {
            base = name.substr(0, dot);
            ext = name.substr(dot);
        }
        int n = 2;
        std::string candidate;
        Json siblings = api_->itemList(volume_, parent);
        do {
            candidate = base + " (" + std::to_string(n) + ")" + ext;
            ++n;
            bool taken = false;
            for (const auto& it : siblings.array()) {
                if (it.get("name").asString() == candidate) {
                    taken = true;
                    break;
                }
            }
            if (!taken) break;
        } while (n < 1000);
        std::cout << "renamed to " << candidate << "\n";
        name = candidate;
    }
    Json meta = api_->itemPut(volume_, name, parent, src);
    std::cout << "stored " << name << " uid=" << meta.get("uid").asString()
              << " (" << formatSize(meta.get("size").asInt(0)) << ")\n";
    return 0;
}

// Child names of a volume folder, name -> uid (idempotent tree import).
std::map<std::string, std::string> Cli::childNames(const std::string& vol,
                                                   const std::string& parent) {
    std::map<std::string, std::string> out;
    Json items = api_->itemList(vol, parent);
    for (const auto& it : items.array())
        out[it.get("name").asString()] = it.get("uid").asString();
    return out;
}

// ---- recursive tree import/export (P1: bulk migration) ------------------
struct SyncStats {
    int64_t files = 0;
    int64_t dirs = 0;
    int64_t bytes = 0;
    int64_t skipped = 0;
    int64_t deleted = 0;
};

// Import or delta-sync a directory tree. In sync mode a file whose name,
// size and mtime match the stored item is skipped; with deleteRemote,
// remote children missing from the source move to trash. Re-running is
// idempotent: existing folders are reused by name.
int Cli::syncTree(const std::string& srcDir, const std::string& parentIn,
                  bool sync, bool deleteRemote) {
    std::string parent = parentIn.empty() ? "0" : parentIn;
    struct stat st;
    if (::stat(srcDir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        std::cerr << (sync ? "sync -r" : "put -r") << ": not a directory: "
                  << srcDir << "\n";
        return 1;
    }
    SyncStats s;
    // stack of (filesystem path, volume parent uid)
    std::vector<std::pair<std::string, std::string>> stack;
    stack.push_back({srcDir, parent});
    while (!stack.empty()) {
        auto [dirPath, volParent] = stack.back();
        stack.pop_back();
        auto children = childNames(volume_, volParent);
        DIR* d = ::opendir(dirPath.c_str());
        if (!d) {
            std::cerr << (sync ? "sync -r" : "put -r") << ": cannot open "
                      << dirPath << "\n";
            continue;
        }
        struct dirent* e;
        std::vector<std::string> subdirs;
        std::set<std::string> srcNames;
        while ((e = ::readdir(d)) != nullptr) {
            std::string name = e->d_name;
            if (name == "." || name == "..") continue;
            std::string full = dirPath + "/" + name;
            struct stat es;
            if (::stat(full.c_str(), &es) != 0) continue;
            srcNames.insert(name);
            if (S_ISDIR(es.st_mode)) {
                subdirs.push_back(name);
            } else if (S_ISREG(es.st_mode)) {
                auto it = children.find(name);
                if (sync && it != children.end()) {
                    Json cur = api_->itemMeta(volume_, it->second);
                    if (cur.get("size").asInt(-1) ==
                            static_cast<int64_t>(es.st_size) &&
                        cur.get("mtime").asInt(-1) ==
                            static_cast<int64_t>(es.st_mtime)) {
                        ++s.skipped;
                        continue;
                    }
                }
                Json meta = api_->itemPut(volume_, name, volParent, full);
                // preserve mtime (and record source path for provenance)
                Json patch = Json::makeObject();
                patch.set("mtime", static_cast<double>(es.st_mtime));
                api_->itemMetaSet(volume_, meta.get("uid").asString(), patch,
                                  {}, 0);
                ++s.files;
                s.bytes += es.st_size;
            }
        }
        ::closedir(d);
        if (deleteRemote) {
            for (const auto& [name, uid] : children) {
                if (srcNames.count(name)) continue;
                rmTree(volume_, uid);
                ++s.deleted;
            }
        }
        for (const auto& name : subdirs) {
            std::string full = dirPath + "/" + name;
            std::string uid;
            auto it = children.find(name);
            if (it != children.end()) {
                uid = it->second;  // folder already exists: reuse
            } else {
                Json meta = api_->itemMkdir(volume_, name, volParent);
                uid = meta.get("uid").asString();
            }
            ++s.dirs;
            stack.push_back({full, uid});
        }
    }
    if (sync) {
        std::cout << "synced " << s.files << " file(s), " << s.skipped
                  << " skipped, " << s.deleted << " deleted, " << s.dirs
                  << " folder(s), " << formatSize(s.bytes) << "\n";
    } else {
        std::cout << "imported " << s.files << " file(s), " << s.dirs
                  << " folder(s), " << formatSize(s.bytes) << "\n";
    }
    return 0;
}

int Cli::cmdPutRecursive(const std::string& srcDir,
                         const std::string& parentIn) {
    return syncTree(srcDir, parentIn, false, false);
}

// Move an item and (for folders) all descendants to trash, so --delete
// can mirror a source that dropped a whole subtree.
void Cli::rmTree(const std::string& vol, const std::string& uid) {
    Json meta = api_->itemMeta(vol, uid);
    if (meta.get("type").asString() == "folder") {
        Json kids = api_->itemList(vol, uid);
        for (const auto& kid : kids.array())
            rmTree(vol, kid.get("uid").asString());
    }
    api_->itemRm(vol, uid);
}

int Cli::cmdSync(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (hasFlag(args, "-r")) {
        bool deleteRemote = hasFlag(args, "--delete");
        bool watch = hasFlag(args, "--watch");
        int quietMs = 2000;
        std::string q = optValue(args, "--quiet");
        if (!q.empty()) {
            try {
                quietMs = std::stoi(q);
            } catch (const std::exception&) {
                quietMs = 0;
            }
            if (quietMs <= 0) {
                std::cerr << "sync: invalid --quiet: " << q << "\n";
                return 1;
            }
        }
        if (args.empty()) {
            std::cerr << "sync -r <dir> [--parent <uid>] [--delete] "
                          "[--watch [--quiet <ms>]]\n";
            return 1;
        }
        std::string parent = optValue(args, "--parent", "0");
        if (parent != "0") parent = resolveItemUid(parent);
        if (watch) {
            // one initial import, then keep the tree in sync whenever
            // the source quiets down
            std::string dir = args[0];
            syncTree(dir, parent, true, deleteRemote);
            cli::DirWatcher watcher(dir, quietMs, [this, dir, parent,
                                                    deleteRemote] {
                syncTree(dir, parent, true, deleteRemote);
            });
            return watcher.run();
        }
        return syncTree(args[0], parent, true, deleteRemote);
    }
    std::cerr << "sync -r <dir> [--parent <uid>] [--delete] "
                  "[--watch [--quiet <ms>]]\n";
    return 1;
}

// Export a folder tree to a local directory (mtime restored from items).
int Cli::cmdGetRecursive(const std::string& uid, const std::string& dstDir) {
    Json meta = api_->itemMeta(volume_, uid);
    if (meta.get("type").asString() != "folder") {
        std::cerr << "get -r: not a folder: " << uid << "\n";
        return 1;
    }
    if (::mkdir(dstDir.c_str(), 0755) != 0 && errno != EEXIST) {
        std::cerr << "get -r: cannot create " << dstDir << "\n";
        return 1;
    }
    int64_t files = 0;
    int64_t dirs = 0;
    // stack of (volume uid, local dir)
    std::vector<std::pair<std::string, std::string>> stack;
    stack.push_back({uid, dstDir});
    while (!stack.empty()) {
        auto [volUid, localDir] = stack.back();
        stack.pop_back();
        Json items = api_->itemList(volume_, volUid);
        for (const auto& item : items.array()) {
            std::string name = item.get("name").asString();
            std::string childUid = item.get("uid").asString();
            std::string local = localDir + "/" + name;
            if (item.get("type").asString() == "folder") {
                if (::mkdir(local.c_str(), 0755) == 0 || errno == EEXIST) {
                    ++dirs;
                    stack.push_back({childUid, local});
                }
            } else {
                api_->itemGet(volume_, childUid, local);
                // restore mtime from the item metadata
                struct timespec ts[2];
                ts[0].tv_sec = static_cast<time_t>(
                    item.get("atime").asNumber(0));
                ts[0].tv_nsec = 0;
                ts[1].tv_sec = static_cast<time_t>(
                    item.get("mtime").asNumber(0));
                ts[1].tv_nsec = 0;
                ::utimensat(AT_FDCWD, local.c_str(), ts, 0);
                ++files;
            }
        }
    }
    std::cout << "exported " << files << " file(s), " << dirs
              << " folder(s)\n";
    return 0;
}

int Cli::cmdGet(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (hasFlag(args, "-r")) {
        if (args.size() < 2) {
            std::cerr << "get -r <uid> <dst-dir>\n";
            return 1;
        }
        return cmdGetRecursive(resolveUid(args[0]), args[1]);
    }
    if (args.size() < 2) {
        std::cerr << "get <uid> <dst-path>\n";
        return 1;
    }
    api_->itemGet(volume_, resolveUid(args[0]), args[1]);
    std::cout << "fetched " << args[0] << " -> " << args[1] << "\n";
    return 0;
}

int Cli::cmdRm(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "rm <uid>\n";
        return 1;
    }
    std::string uid = resolveUid(args[0]);
    api_->itemRm(volume_, uid);
    std::cout << "moved to trash: " << uid << "\n";
    return 0;
}

int Cli::cmdTrash(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool json = hasFlag(args, "-j");
    Json trash = api_->itemTrash(volume_);
    printItems(trash, false, json, "");
    if (!json)
        std::cout << "total " << trash.size() << " items in trash\n";
    return 0;
}

int Cli::cmdUndelete(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "undelete <uid>\n";
        return 1;
    }
    std::string uid = resolveUid(args[0]);
    api_->itemUndelete(volume_, uid);
    std::cout << "restored: " << uid << "\n";
    return 0;
}

int Cli::cmdPurge(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "purge <uid>\n";
        return 1;
    }
    std::string uid = resolveUid(args[0]);
    api_->itemPurge(volume_, uid);
    std::cout << "purged: " << uid << "\n";
    return 0;
}

int Cli::cmdCp(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() < 2) {
        std::cerr << "cp <uid> <new-name> [--parent <uid>]\n";
        return 1;
    }
    std::string parent = optValue(args, "--parent", "");
    if (parent.empty() && args.size() > 2 && args[2].rfind("--", 0) != 0) {
        parent = args[2];
    }
    if (!parent.empty() && parent != "0") parent = resolveItemUid(parent);
    Json meta = api_->itemCopy(volume_, resolveUid(args[0]), args[1], parent);
    std::cout << "copied to " << meta.get("name").asString()
              << " uid=" << meta.get("uid").asString() << "\n";
    return 0;
}

int Cli::cmdDup(int argc, char** argv) {
    (void)argc;
    (void)argv;
    Json dups = api_->itemDuplicates(volume_);
    for (const auto& d : dups.array()) {
        Json names = d.get("items");
        bool first = true;
        if (names.isArray())
            for (const auto& n : names.array()) {
                if (!first) std::cout << "   == ";
                std::cout << n.asString() << "\n";
                first = false;
            }
    }
    return 0;
}

int Cli::cmdVersions(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "versions <uid> [-j]\n";
        return 1;
    }
    bool json = hasFlag(args, "-j");
    Json revs = api_->itemVersions(volume_, resolveUid(args[0]));
    if (json) {
        printItems(revs, false, true, "");
        return 0;
    }
    for (const auto& r : revs.array()) {
        std::cout << r.get("uid").asString() << "  v"
                  << r.get("version").asInt(1);
        std::string prior = r.get("prior").asString("");
        if (!prior.empty()) std::cout << "  prior=" << prior;
        std::string next = r.get("next").asString("");
        if (!next.empty()) std::cout << "  next=" << next;
        std::cout << "  size=" << r.get("size").asInt(0);
        std::cout << "  name=" << r.get("name").asString();
        std::cout << "\n";
    }
    std::cout << "total " << revs.size() << " revisions\n";
    return 0;
}

int Cli::cmdRelate(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() < 2) {
        std::cerr << "relate <uid> <uid>...\n";
        return 1;
    }
    std::string uid = resolveItemUid(args[0]);
    std::vector<std::string> targets(args.begin() + 1, args.end());
    resolveUids(targets);
    api_->itemRelate(volume_, uid, targets);
    std::cout << "related " << targets.size() << " item(s) to " << uid
              << "\n";
    return 0;
}

int Cli::cmdUnrelate(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() < 2) {
        std::cerr << "unrelate <uid> <uid>...\n";
        return 1;
    }
    std::string uid = resolveItemUid(args[0]);
    std::vector<std::string> targets(args.begin() + 1, args.end());
    resolveUids(targets);
    api_->itemUnrelate(volume_, uid, targets);
    std::cout << "unrelated " << targets.size() << " item(s) from " << uid
              << "\n";
    return 0;
}

int Cli::cmdRelated(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "related <uid> [-j]\n";
        return 1;
    }
    bool json = hasFlag(args, "-j");
    bool longListing = hasFlag(args, "-l");
    Json items = api_->itemRelated(volume_, resolveItemUid(args[0]));
    printItems(items, longListing, json, "");
    if (!json) std::cout << "total " << items.size() << " related\n";
    return 0;
}

int Cli::cmdCollect(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() < 2) {
        std::cerr << "collect <uid> <uid>...\n";
        return 1;
    }
    std::string uid = resolveItemUid(args[0]);
    std::vector<std::string> targets(args.begin() + 1, args.end());
    resolveUids(targets);
    api_->itemCollect(volume_, uid, targets);
    std::cout << "collected " << targets.size() << " item(s) into " << uid
              << "\n";
    return 0;
}

int Cli::cmdUncollect(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() < 2) {
        std::cerr << "uncollect <uid> <uid>...\n";
        return 1;
    }
    std::string uid = resolveItemUid(args[0]);
    std::vector<std::string> targets(args.begin() + 1, args.end());
    resolveUids(targets);
    api_->itemUncollect(volume_, uid, targets);
    std::cout << "removed " << targets.size() << " item(s) from " << uid
              << "\n";
    return 0;
}

int Cli::cmdCollection(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "collection <uid> [-l|-j]\n";
        return 1;
    }
    bool json = hasFlag(args, "-j");
    bool longListing = hasFlag(args, "-l");
    Json items = api_->itemCollection(volume_, resolveItemUid(args[0]));
    printItems(items, longListing, json, "");
    if (json) return 0;
    std::cout << "total " << items.size() << " item(s)\n";
    // playlist-length convenience (US-37): sum audio.duration of the
    // members that carry it
    double total = 0;
    size_t timed = 0;
    for (const auto& item : items.array()) {
        Json d = item.getPath("audio.duration");
        if (d.isNumber()) {
            total += d.asNumber(0);
            ++timed;
        }
    }
    if (timed > 0) {
        int64_t secs = static_cast<int64_t>(total + 0.5);
        std::cout << "duration " << (secs / 60) << "m " << (secs % 60)
                  << "s (" << timed << " of " << items.size()
                  << " item(s) with audio.duration)\n";
    }
    return 0;
}

int Cli::cmdMkdir(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    (void)hasFlag(args, "-l");
    (void)hasFlag(args, "-j");
    if (args.empty()) {
        std::cerr << "mkdir <name> [--parent <uid>]\n";
        return 1;
    }
    std::string parent = optValue(args, "--parent", "0");
    if (parent == "0" && args.size() > 1 && args[1].rfind("--", 0) != 0) {
        parent = args[1];
    }
    std::string name = args[0];
    // a path creates the last component under the existing parent path
    // (an item name containing '/' would be unreachable through the
    // path-addressed commands and the FUSE mount)
    auto slash = name.rfind('/');
    if (slash != std::string::npos) {
        if (parent != "0") {
            std::cerr << "mkdir: combine a path with --parent\n";
            return 1;
        }
        std::string dir = name.substr(0, slash);
        name = name.substr(slash + 1);
        if (name.empty() || dir.empty()) {
            std::cerr << "mkdir: invalid path: " << args[0] << "\n";
            return 1;
        }
        parent = resolveItemUid(dir);  // must exist
    }
    if (parent != "0") parent = resolveItemUid(parent);
    Json meta = api_->itemMkdir(volume_, name, parent);
    std::cout << "folder created, uid=" << meta.get("uid").asString() << "\n";
    return 0;
}

int Cli::cmdFsck(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    Json report = api_->fsck(volume_, args);
    std::cout << report.dumpPretty();
    return report.get("error_count").asInt(0) == 0 ? 0 : 1;
}

int Cli::cmdFsinfo(int argc, char** argv) {
    (void)argc;
    (void)argv;
    Json info = api_->fsinfo(volume_);
    std::cout << info.dumpPretty();
    return 0;
}

int Cli::cmdExtract(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool all = false;
    std::vector<std::string> uids;
    for (const auto& a : args) {
        if (a == "--all") all = true;
        else if (a.rfind("--", 0) == 0) {
            std::cerr << "extract: unknown option " << a << "\n";
            return 1;
        } else {
            uids.push_back(resolveUid(a));
        }
    }
    if (!all && uids.empty()) {
        std::cerr << "extract <uid>... | --all\n";
        return 1;
    }
    Json report = api_->itemExtract(volume_, all, uids);
    std::cout << report.dumpPretty();
    return 0;
}

int Cli::cmdThumb(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "thumb <uid> <dst-path> | thumb --regenerate <uid>... | --all\n";
        return 1;
    }
    if (args[0] == "--regenerate" || args[0] == "--all") {
        bool all = args[0] == "--all" || (args.size() > 1 && args[1] == "--all");
        std::vector<std::string> uids;
        for (size_t i = (args[0] == "--regenerate" ? 1 : 1); i < args.size(); ++i) {
            if (args[i] == "--all") continue;
            if (args[i].rfind("--", 0) == 0) {
                std::cerr << "thumb: unknown option " << args[i] << "\n";
                return 1;
            }
            uids.push_back(resolveUid(args[i]));
        }
        if (!all && uids.empty()) {
            std::cerr << "thumb --regenerate <uid>... | --all\n";
            return 1;
        }
        Json report = api_->itemThumbs(volume_, all, uids);
        std::cout << report.dumpPretty();
        return report.get("errors").size() > 0 ? 1 : 0;
    }
    if (args.size() < 2) {
        std::cerr << "thumb <uid> <dst-path>\n";
        return 1;
    }
    const std::string uid = resolveUid(args[0]);
    const std::string& dst = args[1];
    std::ofstream f(dst, std::ios::binary);
    if (!f) {
        std::cerr << "thumb: cannot open " << dst << "\n";
        return 1;
    }
    bool ok = api_->itemThumb(volume_, uid,
                              [&f](const uint8_t* p, int64_t n) {
                                  f.write(reinterpret_cast<const char*>(p),
                                          static_cast<std::streamsize>(n));
                              });
    f.close();
    if (!ok) {
        std::cerr << "thumb: no thumbnail for " << uid << "\n";
        return 1;
    }
    return 0;
}

// mtrigger (spec handbook 3.2.10): list triggers, or fire an event to a
// handler (or all handlers) on an item or the volume.
int Cli::cmdTrigger(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    bool json = hasFlag(args, "-j");
    if (args.empty()) {
        // list registered triggers
        Json report = api_->triggersReport();
        if (json) {
            std::cout << report.dumpPretty();
            return 0;
        }
        if (report.size() == 0) {
            std::cout << "no triggers registered\n";
            return 0;
        }
        for (const auto& t : report.array()) {
            Json evs = t.get("events");
            std::cout << t.get("name").asString();
            if (evs.size() > 0) {
                std::cout << "  [";
                for (size_t i = 0; i < evs.size(); ++i) {
                    if (i) std::cout << ", ";
                    std::cout << evs.array()[i].asString();
                }
                std::cout << "]";
            } else {
                std::cout << "  [all events]";
            }
            std::cout << "\n";
        }
        return 0;
    }
    // fire: trigger [handler] [event] [uid]
    std::string handler = args.size() > 0 ? args[0] : "";
    std::string event = args.size() > 1 ? args[1] : "update";
    std::string uid = args.size() > 2 ? args[2] : "";
    if (!uid.empty()) uid = resolveItemUid(uid);
    // allow the "trigger fire <handler> ..." form too
    if (handler == "fire" || handler == "-f") {
        handler = args.size() > 1 ? args[1] : "";
        event = args.size() > 2 ? args[2] : "update";
        uid = args.size() > 3 ? args[3] : "";
        if (!uid.empty()) uid = resolveItemUid(uid);
    }
    if (args[0].rfind("--", 0) == 0 && args[0] != "--all") {
        std::cerr << "trigger: unknown option " << args[0] << "\n";
        return 1;
    }
    // bare "trigger <handler>" means fire update to that handler
    Json report = api_->itemTrigger(volume_, handler, event, uid);
    std::cout << report.dumpPretty();
    return report.get("errors").size() > 0 ? 1 : 0;
}

// marc (spec quickreference): c create, a add, t toc, x extract;
// modifiers +v verbose, +z compression (reserved), archive "-" =
// stdin/stdout.
int Cli::cmdMarc(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "marc c|a|t|x <archive> <uid>...\n";
        return 1;
    }
    std::string op = args[0];
    // modifiers may be glued to the op: "cv", "cz", "cvz"
    bool verbose = false;
    bool compression = false;
    std::string flags;
    for (char c : op) {
        if (c == 'v') verbose = true;
        if (c == 'z') compression = true;
        if (c == 'p') flags += 'p';
    }
    std::string base;
    for (char c : op)
        if (c != 'v' && c != 'z' && c != 'p') base.push_back(c);
    if (base != "c" && base != "a" && base != "t" && base != "x") {
        std::cerr << "marc: unknown operation: " << op << "\n";
        return 1;
    }
    args.erase(args.begin());
    if (args.empty()) {
        std::cerr << "marc " << base << " <archive> <uid>...\n";
        return 1;
    }
    std::string archive = args[0];
    args.erase(args.begin());
    if (base == "t") {
        Json toc = api_->archiveToc(archive);
        std::cout << toc.dumpPretty();
        return 0;
    }
    if (base == "x") {
        std::string parent = optValue(args, "--parent", "0");
        if (parent != "0") parent = resolveItemUid(parent);
        std::vector<std::string> rest;
        for (const auto& a : args)
            if (a.rfind("--", 0) != 0) rest.push_back(a);
        (void)rest;
        Json report = api_->archiveExtract(volume_, archive, parent);
        std::cout << report.dumpPretty();
        return report.get("errors").size() > 0 ? 1 : 0;
    }
    if (args.empty()) {
        std::cerr << "marc " << base << " " << archive << " <uid>...\n";
        return 1;
    }
    if (base == "c") {
        resolveUids(args);
        Json report = api_->archiveCreate(volume_, archive, args, verbose,
                                          compression);
        std::cout << report.dumpPretty();
        return 0;
    }
    resolveUids(args);
    Json report = api_->archiveAdd(volume_, archive, args, verbose,
                                   compression);
    std::cout << report.dumpPretty();
    (void)flags;
    return 0;
}

int Cli::cmdAgg(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "agg <pipeline.json | @file>\n";
        return 1;
    }
    std::string text;
    if (args[0][0] == '@') {
        std::ifstream in(args[0].substr(1));
        if (!in) {
            std::cerr << "cannot read " << args[0].substr(1) << "\n";
            return 1;
        }
        text.assign(std::istreambuf_iterator<char>(in),
                   std::istreambuf_iterator<char>());
    } else {
        text = args[0];
    }
    Json pipeline;
    if (!Json::parse(text, pipeline)) {
        std::cerr << "invalid pipeline JSON\n";
        return 1;
    }
    Json out = api_->itemAggregate(volume_, pipeline);
    std::cout << out.dumpPretty();
    return 0;
}
int Cli::cmdAnalyze(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() != 1) {
        std::cerr << "analyze <uid>\n";
        return 1;
    }
    Json out = api_->itemAnalyze(volume_, resolveUid(args[0]));
    std::cout << out.dumpPretty();
    return 0;
}

int Cli::cmdCite(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.size() != 2) {
        std::cerr << "cite <uid> <doi|arxiv-id|isbn>\n";
        return 1;
    }
    Json out = api_->itemCite(volume_, resolveUid(args[0]),
                                args[1]);
    std::cout << out.dumpPretty();
    return 0;
}

int Cli::cmdExport(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    // citation interchange (milestone 7): bibtex (default) or csl
    std::string format = optValue(args, "--format", "bibtex");
    if (format != "bibtex" && format != "csl") {
        std::cerr << "export: --format must be bibtex or csl\n";
        return 1;
    }
    if (args.empty()) {
        std::cerr << "export <uid>... [--format bibtex|csl]\n";
        return 1;
    }
    resolveUids(args);
    Json out = api_->itemExportCitation(volume_, args, format);
    std::cout << out.get("output").asString("");
    return 0;
}

int Cli::cmdSearch(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "search save <name> <query-json> [-l|-j]|"
                     "search rm <name>|search list|"
                     "search run <name>\n";
        return 1;
    }
    std::string sub = args[0];
    args.erase(args.begin());
    if (sub == "save") {
        if (args.size() < 2) {
            std::cerr << "search save <name> <query-json>\n";
            return 1;
        }
        Json query;
        if (!Json::parse(args[1], query)) {
            std::cerr << "invalid query JSON\n";
            return 1;
        }
        Json r = api_->searchSave(volume_, args[0], query, "", false);
        std::cout << "saved search <" << r.get("name").asString() << ">\n";
        return 0;
    }
    if (sub == "rm") {
        if (args.empty()) {
            std::cerr << "search rm <name>\n";
            return 1;
        }
        if (!api_->searchDelete(volume_, args[0])) {
            std::cerr << "no saved search <" << args[0] << ">\n";
            return 1;
        }
        std::cout << "removed\n";
        return 0;
    }
    if (sub == "list") {
        Json searches = api_->searchList(volume_);
        for (const auto& e : searches.array())
            std::cout << e.get("name").asString() << " "
                      << e.get("query").dump() << "\n";
        return 0;
    }
    if (sub == "run") {
        if (args.empty()) {
            std::cerr << "search run <name>\n";
            return 1;
        }
        Json hits = api_->searchRun(volume_, args[0], 0, -1);
        printItems(hits, hasFlag(args, "-l"), hasFlag(args, "-j"), "");
        return 0;
    }
    std::cerr << "unknown search subcommand: " << sub << "\n";
    return 1;
}
int Cli::cmdHist(int argc, char** argv) {
    return printHistogram(argsToVector(argc, argv, 0));
}

// Shared by `hist key [range] [buckets]` and `find -H key:` (mfind -H).
int Cli::printHistogram(const std::vector<std::string>& args) {
    if (args.empty()) {
        std::cerr << "hist <key> [rangeStart..rangeEnd] [buckets]\n";
        return 1;
    }
    std::string key = args[0];
    // `hist key:` / `mfind -H key:` — the trailing ':' marks the key to
    // aggregate (spec quickreference); strip it so getPath() works.
    if (!key.empty() && key.back() == ':') key.pop_back();
    if (key.empty()) {
        std::cerr << "hist <key> [rangeStart..rangeEnd] [buckets]\n";
        return 1;
    }
    double start = 0, end = 0;
    int64_t buckets = 10;
    if (args.size() > 1) {
        auto pos = args[1].find("..");
        if (pos != std::string::npos) {
            Json a = parseSmartValue(args[1].substr(0, pos));
            Json b = parseSmartValue(args[1].substr(pos + 2));
            start = a.asNumber(0);
            end = b.asNumber(0);
        } else {
            // `hist key 20`: bucket count without an explicit range
            try {
                buckets = std::stoll(args[1]);
            } catch (...) {
            }
        }
    }
    if (args.size() > 2) {
        try {
            buckets = std::stoll(args[2]);
        } catch (...) {
        }
    }
    Json h = api_->itemHistogram(volume_, key, start, end, buckets);
    std::cout << h.dumpPretty();
    return 0;
}

int Cli::cmdLogin(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty()) {
        std::cerr << "login <username>\n";
        return 1;
    }
    std::string username = args[0];
    std::string secret;
    const char* env = ::getenv("METAFS_PASSWORD");
    if (env) {
        secret = env;
    } else {
        std::cout << "password: ";
        std::flush(std::cout);
        std::getline(std::cin, secret);
    }
    Json result = api_->authLogin(username, secret);
    std::cout << "token: " << result.get("token").asString() << "\n";
    return 0;
}

int Cli::cmdQuota(int argc, char** argv) {
    std::vector<std::string> args = argsToVector(argc, argv, 0);
    std::string username;
    int64_t setQuota = 0;
    bool setting = false;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--set" && i + 1 < args.size()) {
            setting = true;
            ++i;
            if (args[i] == "unlimited" || args[i] == "none") {
                setQuota = -1;
            } else {
                double bytes = 0;
                if (!parseStorageSize(args[i], bytes))
                    throw Error(Errc::Invalid,
                                "bad quota size: " + args[i] +
                                    " (use 10MB, 1.5GB, ... or unlimited)");
                setQuota = static_cast<int64_t>(bytes);
            }
        } else if (args[i].rfind("--", 0) != 0) {
            username = args[i];
        }
    }
    Json result = setting ? api_->userQuotaSet(username, setQuota)
                          : api_->userQuota(username);
    std::cout << "user:      " << result.get("user").asString() << "\n"
              << "quota:     " << formatQuota(result.get("quota").asInt(-1))
              << "\n"
              << "usage:     " << formatQuota(result.get("usage").asInt(0))
              << "\n"
              << "available: "
              << formatQuota(result.get("available").asInt(-1)) << "\n"
              << "items:     " << result.get("items").asNumber(0) << "\n";
    return 0;
}

int Cli::cmdUsers(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (!args.empty() && args[0] == "register") {
        if (args.size() < 3) {
            std::cerr << "users register <username> <secret> [--admin]\n";
            return 1;
        }
        bool admin = hasFlag(args, "--admin");
        Json result = api_->authRegister(args[1], args[2], admin);
        std::cout << result.dumpPretty();
        return 0;
    }
    std::cerr << "users register <username> <secret> [--admin]\n";
    return 1;
}

int Cli::cmdBusy(int argc, char** argv) {
    auto args = argsToVector(argc, argv, 0);
    if (args.empty() || args[0] != "format") {
        std::cerr << "busy format                            empty the volume "
                     "(metabusy)\n";
        return 1;
    }
    // Empty the volume through the regular trash+purge path: move
    // everything to trash, then purge the trash entirely.
    Json root = api_->itemList(volume_, "0");
    std::vector<std::string> topUids;
    for (const auto& it : root.array())
        topUids.push_back(it.get("uid").asString());
    for (const auto& uid : topUids) rmTree(volume_, uid);
    Json trash = api_->itemTrash(volume_);
    for (const auto& it : trash.array())
        api_->itemPurge(volume_, it.get("uid").asString());
    std::cout << "volume <" << volume_ << "> emptied\n";
    return 0;
}

} // namespace metafs
