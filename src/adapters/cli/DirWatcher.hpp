#pragma once

#include <functional>
#include <map>
#include <string>

namespace metafs {
namespace cli {

// Recursive inotify directory watcher with a quiet-period callback:
// when the tree has been event-free for quietMs, onQuiet() runs (and
// runs again after every further burst). Used by `mfs sync --watch`
// to auto-import e.g. a camera folder. Every quiet callback re-walks
// the source tree, so a missed event only delays the next import, it
// never loses a file. POSIX/Linux only, no dependencies.
class DirWatcher {
public:
    // root: directory to watch recursively. quietMs: event-free
    // period before onQuiet fires. onQuiet: the sync callback.
    DirWatcher(std::string root, int quietMs,
               std::function<void()> onQuiet);

    // Blocks on inotify + poll until SIGINT. Returns 0 on clean stop,
    // nonzero on setup failure or a failed callback (message on
    // stderr).
    int run();

private:
    void addTree(const std::string& dir);

    std::string root_;
    int quietMs_;
    std::function<void()> onQuiet_;
    int fd_ = -1;
    std::map<int, std::string> paths_;  // watch descriptor -> directory
};

}  // namespace cli
}  // namespace metafs
