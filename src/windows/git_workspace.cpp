#include "windows/git_workspace.h"

#include "document/document.h"
#include "windows/files.h"

#include <objbase.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <initializer_list>
#include <memory>
#include <set>
#include <span>
#include <utility>

namespace zort {
namespace {

using namespace std::chrono_literals;
using Path = std::filesystem::path;

struct CloseHandleOnExit {
    void operator()(void* value) const { CloseHandle(value); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;

struct GitOutput {
    DWORD exit_code{};
    std::string text;
    std::string diagnostics;
    std::wstring launch_error;

    bool ok() const { return exit_code == 0 && launch_error.empty(); }

    std::wstring error() const {
        if (!launch_error.empty()) return launch_error;
        const auto& details = diagnostics.empty() ? text : diagnostics;
        const auto last = details.find_last_not_of(" \r\n\t");
        if (last == details.npos) return L"Git 退出码 " + std::to_wstring(exit_code);
        return to_utf16(std::string_view(details).substr(0, std::min<std::size_t>(last + 1, 2400)));
    }
};

std::wstring environment_value(const wchar_t* name) {
    std::wstring value(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    if (value.empty()) return {};
    const auto count = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    if (count >= value.size()) return {};
    value.resize(count);
    return value;
}

Path git_executable() {
    const auto paths = environment_value(L"PATH");
    if (paths.empty()) return {};
    std::array<wchar_t, 32768> found{};
    const auto length = SearchPathW(paths.c_str(), L"git.exe", nullptr, static_cast<DWORD>(found.size()), found.data(), nullptr);
    return length && length < found.size() ? Path(std::wstring_view(found.data(), length)) : Path{};
}

void append_argument(std::wstring& command, std::wstring_view argument) {
    if (!command.empty()) command += L' ';
    command += L'"';
    std::size_t slashes = 0;
    for (const auto ch : argument) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        command.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        command += ch;
        slashes = 0;
    }
    command.append(2 * slashes, L'\\');
    command += L'"';
}

std::vector<wchar_t> git_environment(const Path& repository) {
    constexpr std::wstring_view overridden[]{
        L"GIT_DIR", L"GIT_WORK_TREE", L"GIT_COMMON_DIR", L"GIT_INDEX_FILE", L"GIT_PREFIX",
        L"GIT_OBJECT_DIRECTORY", L"GIT_ALTERNATE_OBJECT_DIRECTORIES", L"GIT_NAMESPACE",
        L"GIT_CEILING_DIRECTORIES", L"GIT_TERMINAL_PROMPT", L"GCM_INTERACTIVE"
    };
    const auto raw = GetEnvironmentStringsW();
    std::vector<std::wstring> values;
    if (raw) {
        for (auto entry = raw; *entry; entry += std::wcslen(entry) + 1) {
            const std::wstring_view line(entry);
            const auto name = line.substr(0, line.find(L'='));
            if (std::ranges::none_of(overridden, [name](auto key) { return workspace_name_equal(name, key); })) {
                values.emplace_back(line);
            }
        }
        FreeEnvironmentStringsW(raw);
    }
    values.emplace_back(L"GIT_TERMINAL_PROMPT=0");
    values.emplace_back(L"GCM_INTERACTIVE=Never");
    const auto ceiling = repository.parent_path().native();
    if (!ceiling.empty() && ceiling.find(L';') == ceiling.npos) {
        values.push_back(L"GIT_CEILING_DIRECTORIES=" + ceiling);
    }
    std::ranges::sort(values, [](const auto& a, const auto& b) {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    std::vector<wchar_t> result;
    for (const auto& value : values) {
        result.insert(result.end(), value.begin(), value.end());
        result.push_back(0);
    }
    result.push_back(0);
    return result;
}

constexpr std::size_t git_output_limit = 16 * 1024;

void drain_pipe(HANDLE pipe, std::string& output, std::size_t limit = git_output_limit) {
    std::array<char, 4096> buffer{};
    for (int i = 0; i < 16; ++i) {
        DWORD available{}, count{};
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) || !available ||
            !ReadFile(pipe, buffer.data(), std::min<DWORD>(available, static_cast<DWORD>(buffer.size())), &count, nullptr)) break;
        output.append(buffer.data(), std::min<std::size_t>(count, limit - output.size()));
    }
}

struct ProcessPipe {
    Handle read, write;

    bool open(SECURITY_ATTRIBUTES& attributes) {
        HANDLE read_end{}, write_end{};
        if (!CreatePipe(&read_end, &write_end, &attributes, 0)) return false;
        read.reset(read_end);
        write.reset(write_end);
        return SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0) != FALSE;
    }
};

Handle git_input(SECURITY_ATTRIBUTES& attributes, const Path& repository, std::string_view data) {
    if (data.empty()) {
        const auto input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &attributes, OPEN_EXISTING, 0, nullptr);
        return Handle(input == INVALID_HANDLE_VALUE ? nullptr : input);
    }

    wchar_t name[39]{};
    GUID id{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, static_cast<int>(std::size(name)))) return {};
    const auto path = repository / L".git" / (L"zort-git-" + std::wstring(name) + L".tmp");
    const auto file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  &attributes, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    Handle input(file);
    while (!data.empty()) {
        DWORD written{};
        const auto size = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1024 * 1024));
        if (!WriteFile(file, data.data(), size, &written, nullptr) || !written) return {};
        data.remove_prefix(written);
    }
    if (!SetFilePointerEx(file, {}, nullptr, FILE_BEGIN)) return {};
    return input;
}

GitOutput run_git(const Path& git, const Path& repository, std::initializer_list<std::wstring_view> arguments,
                  std::chrono::seconds timeout = 30s, std::span<const std::wstring_view> paths = {},
                  std::string_view standard_input = {}) {
    GitOutput result;
    if (git.empty()) {
        result.launch_error = L"找不到 git.exe。请检查 Git 是否已安装并加入 PATH。";
        return result;
    }

    std::wstring command;
    for (const auto arg : {std::wstring_view(git.native()), std::wstring_view(L"--literal-pathspecs"),
                           std::wstring_view(L"--no-optional-locks")}) append_argument(command, arg);
    for (const auto arg : arguments) append_argument(command, arg);
    for (const auto path : paths) append_argument(command, path);

    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    ProcessPipe output, diagnostics;
    if (!output.open(attributes) || !diagnostics.open(attributes)) {
        result.launch_error = L"无法创建 Git 输出管道。";
        return result;
    }
    const auto input = git_input(attributes, repository, standard_input);
    if (!input) {
        result.launch_error = L"无法打开 Git 的标准输入。";
        return result;
    }
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = input.get();
    start.hStdOutput = output.write.get();
    start.hStdError = diagnostics.write.get();
    auto environment = git_environment(repository);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(git.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                        environment.data(), repository.c_str(), &start, &process)) {
        const auto error = GetLastError();
        result.launch_error = L"无法启动 Git。Windows 错误 " + std::to_wstring(error);
        return result;
    }
    const Handle child(process.hProcess), thread(process.hThread);
    output.write.reset();
    diagnostics.write.reset();

    const Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool in_job = job &&
        SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) &&
        AssignProcessToJobObject(job.get(), child.get());
    ResumeThread(thread.get());

    const auto limit = std::ranges::find(arguments, std::wstring_view{L"-z"}) != arguments.end()
        ? result.text.max_size() : git_output_limit;
    const auto collect = [&] {
        drain_pipe(output.read.get(), result.text, limit);
        drain_pipe(diagnostics.read.get(), result.diagnostics);
    };
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        collect();
        const auto state = WaitForSingleObject(child.get(), 25);
        if (state == WAIT_OBJECT_0) break;
        if (state == WAIT_FAILED || std::chrono::steady_clock::now() >= deadline) {
            if (in_job) TerminateJobObject(job.get(), 1);
            else TerminateProcess(child.get(), 1);
            result.launch_error = state == WAIT_FAILED ? L"无法等待 Git 命令结束。" : L"Git 命令超时。";
            return result;
        }
    }
    collect();
    if (!GetExitCodeProcess(child.get(), &result.exit_code)) result.launch_error = L"无法读取 Git 的退出状态。";
    return result;
}

std::wstring commit_message(const std::wstring& file) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t time[24]{};
    swprintf_s(time, L"%04u-%02u-%02u %02u:%02u ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    auto message = std::wstring(time) + file;
    std::ranges::replace(message, L'\r', L' ');
    std::ranges::replace(message, L'\n', L' ');
    return message;
}

bool is_asset_path(std::wstring_view path, std::wstring_view folder) {
    return !folder.empty() && path.size() > folder.size() && path[folder.size()] == L'/' &&
           workspace_name_equal(path.substr(0, folder.size()), folder);
}

template<class Included>
bool check_other_staged(const Path& git, const Path& repository, GitWorkspace::Result& result, Included included) {
    const auto staged = run_git(git, repository, {L"diff", L"--cached", L"--name-only", L"--no-renames", L"-z"});
    if (!staged.ok()) {
        result.error = staged.error();
        return false;
    }
    const std::string_view paths = staged.text;
    for (std::size_t start = 0; start < paths.size();) {
        const auto end = paths.find('\0', start);
        if (!included(to_utf16(paths.substr(start, end - start)))) {
            result.other_staged = true;
            break;
        }
        if (end == paths.npos) break;
        start = end + 1;
    }
    return true;
}

bool commit_file(const Path& git, const Path& repository, const Path& file, const Path& assets,
                 GitWorkspace::Result& result) {
    const auto name = file.generic_wstring();
    const auto asset_name = assets.generic_wstring();
    const std::wstring_view scope[]{name, asset_name};
    const auto paths = std::span{scope}.first(assets.empty() ? 1 : 2);
    const auto status = run_git(git, repository,
        {L"status", L"--porcelain=v1", L"-z", L"--untracked-files=all", L"--no-renames", L"--"}, 30s, paths);
    if (!status.ok()) {
        result.error = status.error();
        return false;
    }
    if (status.text.empty()) return false;

    bool changed[2]{};
    bool untracked[2]{};
    const std::string_view changes = status.text;
    for (std::size_t start = 0; start < changes.size();) {
        const auto end = changes.find('\0', start);
        const auto entry = changes.substr(start, end - start);
        if (entry.size() > 3) {
            const auto index = is_asset_path(to_utf16(entry.substr(3)), asset_name) ? 1 : 0;
            changed[index] = true;
            untracked[index] = untracked[index] || entry.starts_with("?? ");
        }
        if (end == changes.npos) break;
        start = end + 1;
    }
    std::vector<std::wstring_view> commit_paths, new_paths;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (changed[i]) commit_paths.push_back(paths[i]);
        if (untracked[i]) new_paths.push_back(paths[i]);
    }
    if (commit_paths.empty()) return false;

    if (!check_other_staged(git, repository, result, [&](std::wstring_view path) {
            return (changed[0] && workspace_name_equal(path, name)) || (changed[1] && is_asset_path(path, asset_name));
        })) return false;

    if (!new_paths.empty()) {
        // Register new paths so commit --only can include them without using other staged files.
        const auto added = run_git(git, repository, {L"add", L"--intent-to-add", L"--"}, 30s, new_paths);
        if (!added.ok()) {
            result.error = added.error();
            return false;
        }
    }
    const auto committed = run_git(git, repository,
        {L"commit", L"--only", L"-m", commit_message(name), L"--"}, 30s, commit_paths);
    if (committed.ok()) return true;
    // A staged file may already match HEAD on disk, or another tool may have just committed it.
    const auto differs = run_git(git, repository, {L"diff", L"--quiet", L"HEAD", L"--"}, 30s, commit_paths);
    if (!differs.ok()) result.error = committed.error();
    else result.other_staged = false;
    return false;
}

bool commit_asset_cleanup(const Path& git, const Path& repository, const Path& assets,
                          const std::vector<Path>& removed, GitWorkspace::Result& result) {
    const auto folder = assets.generic_wstring();
    const auto status = run_git(git, repository,
        {L"status", L"--porcelain=v1", L"-z", L"--untracked-files=no", L"--no-renames", L"--", folder});
    if (!status.ok()) {
        result.error = status.error();
        return false;
    }
    const auto name_less = [](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_LESS_THAN;
    };
    std::set<std::wstring, decltype(name_less)> candidates(name_less), deleted(name_less);
    for (const auto& file : removed) candidates.insert(file.generic_wstring());
    std::string pathspec;
    const std::string_view changes = status.text;
    for (std::size_t start = 0; start < changes.size();) {
        const auto end = changes.find('\0', start);
        const auto entry = changes.substr(start, end - start);
        if (entry.size() > 3 && (entry[0] == 'D' || entry[1] == 'D')) {
            const auto path = to_utf16(entry.substr(3));
            if (candidates.contains(path) && GetFileAttributesW((repository / path).c_str()) == INVALID_FILE_ATTRIBUTES) {
                const auto error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                    deleted.insert(path);
                    pathspec.append(entry.substr(3));
                    pathspec += '\0';
                }
            }
        }
        if (end == changes.npos) break;
        start = end + 1;
    }
    if (deleted.empty() || !check_other_staged(git, repository, result,
        [&](const std::wstring& path) { return deleted.contains(path); })) return false;

    const auto committed = run_git(git, repository,
        {L"commit", L"--only", L"-m", commit_message(L"清理无效图片 " + folder),
         L"--pathspec-from-file=-", L"--pathspec-file-nul"}, 30s, {}, pathspec);
    if (!committed.ok()) result.error = committed.error();
    return committed.ok();
}

std::wstring push_current_branch(const Path& git, const Path& repository) {
    const auto branch = run_git(git, repository, {L"symbolic-ref", L"--quiet", L"HEAD"});
    if (!branch.ok()) {
        return branch.exit_code == 1 && branch.launch_error.empty()
            ? L"当前处于分离 HEAD 状态。请将提交保留到有上游的分支后手动推送。" : branch.error();
    }
    const auto local = to_utf16(std::string_view(branch.text).substr(0, branch.text.find_first_of("\r\n")));
    const auto upstream = run_git(git, repository, {L"for-each-ref", L"--count=1",
        L"--format=%(upstream:remotename)%09%(upstream:remoteref)", local});
    if (!upstream.ok()) return upstream.error();

    const std::string_view destination = upstream.text;
    const auto separator = destination.find('\t');
    if (separator == destination.npos || separator == 0) return L"请为当前分支配置远程上游。";
    const auto remote = to_utf16(destination.substr(0, separator));
    const auto target = to_utf16(destination.substr(separator + 1, destination.find_first_of("\r\n") - separator - 1));
    if (remote == L"." || !target.starts_with(L"refs/heads/")) return L"请为当前分支配置远程上游分支。";

    // Use an explicit refspec to push only the branch configured as the upstream.
    const auto pushed = run_git(git, repository, {L"-c", L"remote." + remote + L".mirror=false",
        L"push", L"--no-follow-tags", L"--recurse-submodules=no", L"--", remote, local + L":" + target}, 45s);
    return pushed.ok() ? std::wstring{} : pushed.error();
}

}  // namespace

Path git_repository(const Path& workspace) {
    if (workspace.empty()) return {};
    std::error_code error;
    auto root = std::filesystem::absolute(workspace, error).lexically_normal();
    if (error) return {};
    if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();
    if (std::filesystem::is_directory(root / L".git", error)) return root;
    const auto parent = root.parent_path();
    if (!parent.empty() && parent != root && std::filesystem::is_directory(parent / L".git", error)) return parent;
    return {};
}

GitWorkspace::~GitWorkspace() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
        flushing_ = true;
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void GitWorkspace::pull(HWND owner, const Path& repository) {
    enqueue(owner, {repository, {}, {}, Operation::pull, Clock::now()});
}

void GitWorkspace::saved(HWND owner, const Path& repository, const Path& relative_file, const Path& relative_assets) {
    if (relative_file.empty() || relative_file.has_root_path()) return;
    enqueue(owner, {repository, relative_file, relative_assets, Operation::commit, Clock::now() + 750ms});
}

void GitWorkspace::cleaned(HWND owner, const Path& repository, const Path& relative_assets, std::vector<Path> removed) {
    if (relative_assets.empty() || relative_assets.has_root_path() || removed.empty()) return;
    enqueue(owner, {repository, {}, relative_assets, Operation::cleanup, Clock::now(), std::move(removed)});
}

void GitWorkspace::status(HWND owner, const Path& repository) {
    enqueue(owner, {repository, {}, {}, Operation::status, Clock::now()});
}

bool GitWorkspace::syncing(const Path& repository) {
    if (repository.empty()) return false;
    const std::lock_guard lock(mutex_);
    if (workspace_name_equal(repository.native(), active_sync_.native())) return true;
    return std::ranges::any_of(pending_, [&repository](const Job& job) {
        return job.operation != Operation::status && workspace_name_equal(job.repository.native(), repository.native());
    });
}

void GitWorkspace::enqueue(HWND owner, Job job) {
    {
        const std::lock_guard lock(mutex_);
        const auto existing = std::ranges::find_if(pending_, [&job](const Job& next) {
            return next.operation == job.operation &&
                   workspace_name_equal(next.repository.native(), job.repository.native()) &&
                   workspace_name_equal(next.file.native(), job.file.native());
        });
        if (existing == pending_.end() || job.operation == Operation::cleanup) pending_.push_back(std::move(job));
        else {
            existing->assets = std::move(job.assets);
            existing->ready = job.ready;
        }
        if (!worker_.joinable()) worker_ = std::thread([this, owner] { run(owner); });
    }
    wake_.notify_one();
}

std::vector<GitWorkspace::Result> GitWorkspace::take_results() {
    const std::lock_guard lock(mutex_);
    return std::exchange(results_, {});
}

bool GitWorkspace::flush() {
    const std::lock_guard lock(mutex_);
    flushing_ = true;
    wake_.notify_one();
    return running_ || !pending_.empty() || !results_.empty();
}

void GitWorkspace::run(HWND owner) {
    std::unique_lock lock(mutex_);
    for (;;) {
        if (pending_.empty()) {
            if (stopping_) return;
            wake_.wait(lock);
            continue;
        }
        const auto next = std::ranges::min_element(pending_, {}, &Job::ready);
        const auto ready = next->ready;
        if (!flushing_ && ready > Clock::now()) {
            wake_.wait_until(lock, ready);
            continue;
        }
        auto job = std::move(*next);
        pending_.erase(next);
        running_ = true;
        if (job.operation != Operation::status) active_sync_ = job.repository;
        lock.unlock();

        const auto git = git_executable();
        Result result{job.repository, job.operation, {}};
        std::error_code check;
        if (!std::filesystem::is_directory(job.repository / L".git", check)) {
            result.error = L"找不到仓库的 .git 目录。";
        } else {
            if (job.operation == Operation::pull) {
                const auto output = run_git(git, job.repository, {L"pull", L"--ff-only", L"--no-rebase", L"--no-autostash"}, 45s);
                if (!output.ok()) result.error = output.error();
            } else if (job.operation == Operation::commit || job.operation == Operation::cleanup) {
                const auto committed = job.operation == Operation::cleanup
                    ? commit_asset_cleanup(git, job.repository, job.assets, job.removed, result)
                    : commit_file(git, job.repository, job.file, job.assets, result);
                if (committed) {
                    result.error = push_current_branch(git, job.repository);
                    if (!result.error.empty()) result.operation = Operation::push;
                }
            }
            if (result.error.empty() || (job.operation == Operation::pull && !git.empty())) {
                const auto status = run_git(git, job.repository, {L"status", L"--porcelain=v1", L"--untracked-files=normal"});
                result.clean = status.ok() && status.text.empty();
                if (!status.ok() && result.error.empty()) result.error = status.error();
            }
        }

        lock.lock();
        running_ = false;
        active_sync_.clear();
        results_.push_back(std::move(result));
        if (!stopping_) PostMessageW(owner, git_ready_message, 0, 0);
    }
}

}  // namespace zort
