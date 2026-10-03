#include "adapters/cli/DirWatcher.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <dirent.h>
#include <iostream>
#include <poll.h>
#include <set>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

namespace metafs {
namespace cli {
namespace {

volatile sig_atomic_t g_stop = 0;
void onStopSignal(int) { g_stop = 1; }

}  // namespace

DirWatcher::DirWatcher(std::string root, int quietMs,
                       std::function<void()> onQuiet)
    : root_(std::move(root)),
      quietMs_(quietMs),
      onQuiet_(std::move(onQuiet)) {}

// Add a watch for dir and recurse into its subdirectories.
void DirWatcher::addTree(const std::string& dir) {
    uint32_t mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM |
                    IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF;
    int wd = ::inotify_add_watch(fd_, dir.c_str(), mask);
    if (wd >= 0) paths_[wd] = dir;
    DIR* d = ::opendir(dir.c_str());
    if (!d) return;
    struct dirent* e;
    std::set<std::string> subs;
    while ((e = ::readdir(d)) != nullptr) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        std::string full = dir + "/" + name;
        struct stat st;
        if (::stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
            subs.insert(full);
    }
    ::closedir(d);
    for (const auto& sub : subs) addTree(sub);
}

int DirWatcher::run() {
    fd_ = ::inotify_init1(IN_CLOEXEC);
    if (fd_ < 0) {
        std::cerr << "watch: inotify_init failed: "
                  << std::strerror(errno) << "\n";
        return 1;
    }
    addTree(root_);
    if (paths_.empty()) {
        std::cerr << "watch: cannot watch " << root_ << "\n";
        ::close(fd_);
        return 1;
    }
    std::cerr << "watching " << root_ << " (" << paths_.size()
              << " directories), Ctrl-C to stop\n";
    auto prevHandler = ::signal(SIGINT, onStopSignal);
    bool dirty = false;
    auto deadline = std::chrono::steady_clock::now();
    alignas(alignof(struct inotify_event)) char buf[64 * 1024];
    int rc = 0;
    while (g_stop == 0) {
        if (dirty) {
            if (std::chrono::steady_clock::now() >= deadline) {
                dirty = false;
                try {
                    if (onQuiet_) onQuiet_();
                } catch (const std::exception& e) {
                    std::cerr << "watch: sync failed: " << e.what() << "\n";
                    rc = 1;
                }
            }
        }
        struct pollfd pfd{fd_, POLLIN, 0};
        // poll briefly while dirty (to reach the deadline), longer
        // when idle
        int timeout = dirty ? 100 : 500;
        int pr = ::poll(&pfd, 1, timeout);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        ssize_t n = ::read(fd_, buf, sizeof(buf));
        if (n <= 0) continue;
        ssize_t off = 0;
        while (off < n) {
            const auto* ev = reinterpret_cast<const struct inotify_event*>(
                buf + off);
            off += static_cast<ssize_t>(sizeof(*ev)) +
                   static_cast<ssize_t>(ev->len);
            auto it = paths_.find(ev->wd);
            if (it == paths_.end()) continue;
            if (ev->mask & IN_IGNORED) {  // watch dropped (dir deleted)
                paths_.erase(it);
                continue;
            }
            std::string name =
                ev->len > 0 ? std::string(ev->name, strnlen(ev->name, ev->len))
                            : std::string();
            // a new subdirectory needs a watch of its own
            if ((ev->mask & (IN_CREATE | IN_MOVED_TO)) != 0 &&
                (ev->mask & IN_ISDIR) != 0 && !name.empty())
                addTree(it->second + "/" + name);
            dirty = true;
            deadline = std::chrono::steady_clock::now() +
                       std::chrono::milliseconds(quietMs_);
        }
    }
    ::signal(SIGINT, prevHandler);
    ::close(fd_);
    return rc;
}

}  // namespace cli
}  // namespace metafs
