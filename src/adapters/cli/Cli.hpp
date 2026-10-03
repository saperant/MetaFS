#pragma once

#include "accessapi/IAccessApi.hpp"

#include <map>
#include <string>
#include <vector>

// Build version from Git (see the top-level CMakeLists.txt): a vX.Y.Z
// tag, or the next patch as -dev.N pre-release past it.
#ifndef METAFS_VERSION
#define METAFS_VERSION "0.1.0-dev"
#endif

namespace metafs {

// The `mfs` CLI (milestone 2, network support in milestone 5): all
// subcommands operate through the Access API — locally (LocalAccessApi) or
// over the network (RemoteAccessApi with --remote host:port).
class Cli {
public:
    explicit Cli(AccessApiPtr api) : api_(std::move(api)) {}

    int run(int argc, char** argv);

private:
    int cmdVolume(int argc, char** argv);
    int cmdLs(int argc, char** argv);
    int cmdLsPath(const std::string& path, bool longListing, bool json,
                  const std::string& format);
    int cmdFind(int argc, char** argv);
    int cmdMeta(int argc, char** argv);
    int cmdTag(int argc, char** argv);
    int cmdPut(int argc, char** argv);
    int cmdGet(int argc, char** argv);
    int cmdRm(int argc, char** argv);
    int cmdTrash(int argc, char** argv);
    int cmdUndelete(int argc, char** argv);
    int cmdPurge(int argc, char** argv);
    int cmdCp(int argc, char** argv);
    int cmdDup(int argc, char** argv);
    int cmdVersions(int argc, char** argv);
    int cmdRelate(int argc, char** argv);
    int cmdUnrelate(int argc, char** argv);
    int cmdRelated(int argc, char** argv);
    int cmdCollect(int argc, char** argv);
    int cmdUncollect(int argc, char** argv);
    int cmdCollection(int argc, char** argv);
    int cmdMkdir(int argc, char** argv);
    int cmdFsck(int argc, char** argv);
    int cmdFsinfo(int argc, char** argv);
    int cmdExtract(int argc, char** argv);
    int cmdThumb(int argc, char** argv);
    int cmdTrigger(int argc, char** argv);
    int cmdMarc(int argc, char** argv);
    int cmdPutRecursive(const std::string& srcDir, const std::string& parent);
    int cmdGetRecursive(const std::string& uid, const std::string& dstDir);
    int syncTree(const std::string& srcDir, const std::string& parent,
                 bool sync, bool deleteRemote);
    void rmTree(const std::string& vol, const std::string& uid);
    int cmdSync(int argc, char** argv);
    std::map<std::string, std::string> childNames(const std::string& vol,
                                                  const std::string& parent);
    int cmdHist(int argc, char** argv);
    int cmdAgg(int argc, char** argv);
    int cmdAnalyze(int argc, char** argv);
    int cmdCite(int argc, char** argv);
    int cmdExport(int argc, char** argv);
    int cmdSearch(int argc, char** argv);
    int cmdLogin(int argc, char** argv);
    int cmdUsers(int argc, char** argv);
    int cmdBusy(int argc, char** argv);
    int cmdQuota(int argc, char** argv);
    // `mfs version`: prints the build version, needs no API or storage
    int cmdVersion();
    // `hist key [range] [buckets]` and `find -H key:` share this
    int printHistogram(const std::vector<std::string>& args);
    // Auto-volume: with no --volume and exactly one existing volume,
    // use it; with none or several, fail with a hint. Volume
    // management (`volume ...`) never auto-picks.
    void pickDefaultVolume();
    // Every command that takes an item accepts a uid as-is; anything
    // else resolves through the shared view resolver (a real path, a
    // plain name in the volume root, the .tags tree, view paths), so
    // `mfs tag +x file.odt` works without looking up uids first.
    // Files only (get/rm/tag/... reject folders with a clear error).
    std::string resolveUid(const std::string& arg);
    // Any real item, folders included: parents, collections, relate
    // targets, archive contents, triggers.
    std::string resolveItemUid(const std::string& arg);
    void resolveUids(std::vector<std::string>& args);

    void printItem(const Json& meta, bool longListing, bool json,
                   const std::string& format);
    void printItems(const Json& items, bool longListing, bool json,
                    const std::string& format);
    static void usage();

    AccessApiPtr api_;
    std::string volume_;
    std::string token_;
};

} // namespace metafs
