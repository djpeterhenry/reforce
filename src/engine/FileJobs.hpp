#pragma once
// Small file writes off the render thread: jobs run one at a time, in the order posted, on a worker thread started on
// the first post. The destructor runs whatever is still queued, then stops (nothing posted is lost at quit).
// With `runInline` (deterministic runs, tests) a job runs at once on the caller's thread.

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace reforce::engine {

class FileJobs {
public:
    explicit FileJobs(bool runInline = false) : inline_(runInline) {}
    ~FileJobs();
    FileJobs(const FileJobs&) = delete;
    FileJobs& operator=(const FileJobs&) = delete;

    void post(std::function<void()> job);
    // Until every job posted so far has run (tests).
    void wait();

private:
    void run();

    bool inline_;
    std::mutex mu_;
    std::condition_variable cv_, idle_;
    std::deque<std::function<void()>> jobs_;
    bool stop_ = false, busy_ = false;
    std::thread thread_;
};

// `text` into `path` through a temporary next to it (hidden, per process) and a rename, so a reader never sees half a
// file; creates the folder. `mode` (less the umask) is the new file's from the start: 0600 keeps a secret owner-only.
// The temporary never stays behind. Returns "" or what went wrong.
std::string writeFileAtomic(const std::filesystem::path& path, std::string_view text, unsigned mode = 0666);

}  // namespace reforce::engine
