#include "engine/FileJobs.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace reforce::engine {

FileJobs::~FileJobs() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void FileJobs::post(std::function<void()> job) {
    if (inline_) {
        job();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        jobs_.push_back(std::move(job));
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    }
    cv_.notify_one();
}

void FileJobs::wait() {
    std::unique_lock<std::mutex> lock(mu_);
    idle_.wait(lock, [&] { return jobs_.empty() && !busy_; });
}

void FileJobs::run() {
    pthread_setname_np("reforce.files");
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        cv_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
        if (jobs_.empty()) break;  // stopping, and nothing left
        std::function<void()> job = std::move(jobs_.front());
        jobs_.pop_front();
        busy_ = true;
        lock.unlock();
        job();
        lock.lock();
        busy_ = false;
        if (jobs_.empty()) idle_.notify_all();
    }
    idle_.notify_all();
}

std::string writeFileAtomic(const std::filesystem::path& path, std::string_view text, unsigned mode) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec) return "cannot create " + path.parent_path().string() + ": " + ec.message();
    }
    // Hidden (folder scans never list it) and per process (a test instance writing the same file never shares it).
    const fs::path tmp = path.parent_path() / ("." + path.filename().string() + "." + std::to_string(::getpid()) + ".tmp");
    fs::remove(tmp, ec);  // a stale one (a crash) would keep its old mode through O_CREAT
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode_t(mode));
    if (fd < 0) return "cannot write " + tmp.string() + ": " + std::strerror(errno);
    std::size_t done = 0;
    errno = 0;
    while (done < text.size()) {
        const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += std::size_t(n);
    }
    const int writeErr = done == text.size() ? 0 : errno ? errno : EIO;
    if (::close(fd) != 0 || writeErr) {
        const std::string why = std::strerror(writeErr ? writeErr : errno);
        fs::remove(tmp, ec);
        return "cannot write " + path.string() + ": " + why;
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        const std::string why = ec.message();
        fs::remove(tmp, ec);
        return "cannot write " + path.string() + ": " + why;
    }
    return {};
}

}  // namespace reforce::engine
