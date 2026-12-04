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
        std::filesystem::path notice;
    };

    ~GitWorkspace();
    void pull(HWND owner, const std::filesystem::path& repository);
    bool saved(HWND owner, const std::filesystem::path& repository, const std::filesystem::path& relative_file,
               const std::filesystem::path& relative_assets);
    bool cleaned(HWND owner, const std::filesystem::path& repository, const std::filesystem::path& relative_assets,
                 std::vector<std::filesystem::path> removed);
    void restore(HWND owner, const std::filesystem::path& repository);
    void status(HWND owner, const std::filesystem::path& repository);
    bool syncing(const std::filesystem::path& repository);
    std::vector<Result> take_results();
    void finish_in_background();

private:
    using Clock = std::chrono::steady_clock;
    enum class Phase { queued, committing, push, notice };
    struct Job {
        std::filesystem::path repository;
        std::filesystem::path file;
        std::filesystem::path assets;
        Operation operation;
        Clock::time_point ready;
        std::vector<std::filesystem::path> removed;
        std::wstring branch;
        std::string starting_head;
        std::filesystem::path journal;
        Phase phase{Phase::queued};
        bool other_staged{};
    };

    static bool write_job(const Job& job);
    static bool read_job(Job& job);
    static void sync_job(Job& job, Result& result);
    void start_locked(HWND owner);
    bool enqueue(HWND owner, Job job);
    void run();

    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Job> pending_;
    std::vector<Result> results_;
    std::filesystem::path active_sync_;
    std::thread worker_;
    HWND owner_{};
    bool stopping_{};
};

}  // namespace zort
