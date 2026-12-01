#pragma once

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zort {

inline constexpr UINT git_ready_message = WM_APP + 6;

std::filesystem::path git_repository(const std::filesystem::path& workspace);

class GitWorkspace {
public:
    enum class Operation { pull, commit, cleanup, push, status };
    struct Result {
        std::filesystem::path repository;
        Operation operation;
        std::wstring error;
        bool other_staged{};
        bool clean{};
    };

    ~GitWorkspace();
    void pull(HWND owner, const std::filesystem::path& repository);
    void saved(HWND owner, const std::filesystem::path& repository, const std::filesystem::path& relative_file,
               const std::filesystem::path& relative_assets);
    void cleaned(HWND owner, const std::filesystem::path& repository, const std::filesystem::path& relative_assets,
                 std::vector<std::filesystem::path> removed);
    void status(HWND owner, const std::filesystem::path& repository);
    bool syncing(const std::filesystem::path& repository);
    std::vector<Result> take_results();
    bool flush();

private:
    using Clock = std::chrono::steady_clock;
    struct Job {
        std::filesystem::path repository;
        std::filesystem::path file;
        std::filesystem::path assets;
        Operation operation;
        Clock::time_point ready;
        std::vector<std::filesystem::path> removed;
    };

    void enqueue(HWND owner, Job job);
    void run(HWND owner);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Job> pending_;
    std::vector<Result> results_;
    std::filesystem::path active_sync_;
    std::thread worker_;
    bool running_{};
    bool flushing_{};
    bool stopping_{};
};

}  // namespace zort
