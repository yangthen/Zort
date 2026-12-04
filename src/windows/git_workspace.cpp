#include "windows/git_workspace.h"

#include "document/document.h"
#include "windows/files.h"

#include <objbase.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <iomanip>
#include <initializer_list>
#include <memory>
#include <set>
#include <span>
#include <sstream>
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

std::string_view first_line(std::string_view text) {
    return text.substr(0, text.find_first_of("\r\n"));
}

std::wstring push_branch(const Path& git, const Path& repository, const std::wstring& local) {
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

Path journal_directory(const Path& repository) { return repository / L".git" / L"zort-sync"; }

bool create_journal_directory(const Path& repository) {
    const auto directory = journal_directory(repository);
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const auto attrs = GetFileAttributesW(directory.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

Path new_journal(const Path& repository) {
    if (!create_journal_directory(repository)) return {};
    GUID id{};
    wchar_t name[39]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, static_cast<int>(std::size(name)))) return {};
    FILETIME time{};
    GetSystemTimePreciseAsFileTime(&time);
    const auto timestamp = (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    return journal_directory(repository) / (std::to_wstring(timestamp) + L"-" + name + L".job");
}

Handle lock_repository(const Path& repository) {
    if (!create_journal_directory(repository)) return {};
    const auto lock = journal_directory(repository) / L"worker.lock";
    const auto deadline = std::chrono::steady_clock::now() + 2min;
    for (;;) {
        const auto file = CreateFileW(lock.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) return Handle(file);
        if (GetLastError() != ERROR_SHARING_VIOLATION || std::chrono::steady_clock::now() >= deadline) return {};
        std::this_thread::sleep_for(100ms);
    }
}

bool valid_relative(const Path& path) {
    return !path.empty() && !path.has_root_path() && path.has_filename() &&
           std::ranges::none_of(path, [](const auto& part) { return part == L"." || part == L".."; });
}

bool branch_ref(std::wstring_view branch) {
    return branch.starts_with(L"refs/heads/") && branch.size() > 11 &&
           branch.find_first_of(L" ~^:?*[\\") == branch.npos &&
           std::ranges::none_of(branch, [](wchar_t ch) { return ch < 32 || ch == 127; });
}

std::wstring saved_branch(const Path& repository) {
    auto head = read_file(repository / L".git" / L"HEAD");
    if (!head) return {};
    const auto line = first_line(head->bytes);
    if (!line.starts_with("ref: ")) return {};
    auto ref = to_utf16(line.substr(5));
    return branch_ref(ref) ? ref : std::wstring{};
}

constexpr wchar_t journal_error[] = L"无法记录 Git 同步进度。请检查 .git/zort-sync 目录的权限。";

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
    finish_in_background();
    if (worker_.joinable()) worker_.join();
}

void GitWorkspace::pull(HWND owner, const Path& repository) {
    enqueue(owner, {repository, {}, {}, Operation::pull, Clock::now()});
}

bool GitWorkspace::saved(HWND owner, const Path& repository, const Path& relative_file, const Path& relative_assets) {
    if (!valid_relative(relative_file) || (!relative_assets.empty() && !valid_relative(relative_assets))) return false;
    return enqueue(owner, {repository, relative_file, relative_assets, Operation::commit, Clock::now() + 750ms});
}

bool GitWorkspace::cleaned(HWND owner, const Path& repository, const Path& relative_assets, std::vector<Path> removed) {
    if (removed.empty()) return true;
    if (!valid_relative(relative_assets)) return false;
    return enqueue(owner, {repository, {}, relative_assets, Operation::cleanup, Clock::now(), std::move(removed)});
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

bool GitWorkspace::write_job(const Job& job) {
    if (job.journal.empty()) return false;
    std::wostringstream output;
    output << L"ZORTSYNC1 " << (job.operation == Operation::cleanup) << L' ' << static_cast<unsigned>(job.phase)
           << L' ' << job.other_staged << L' ' << std::quoted(job.branch) << L' '
           << std::quoted(to_utf16(job.starting_head)) << L'\n'
           << std::quoted(job.file.native()) << L'\n' << std::quoted(job.assets.native()) << L'\n';
    for (const auto& path : job.removed) output << std::quoted(path.native()) << L'\n';
    return write_file(job.journal, to_utf8(output.str()), file_stamp(job.journal)) == SaveResult::saved;
}

bool GitWorkspace::read_job(Job& job) {
    const auto attrs = GetFileAttributesW(job.journal.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    const auto data = read_file(job.journal);
    if (!data || data->bytes.find('\0') != data->bytes.npos) return false;
    std::wistringstream input(to_utf16(data->bytes));
    std::wstring magic, start, file, assets, removed;
    unsigned phase{};
    bool cleanup{};
    if (!(input >> magic >> cleanup >> phase >> job.other_staged >> std::quoted(job.branch) >> std::quoted(start) >>
          std::quoted(file) >> std::quoted(assets)) || magic != L"ZORTSYNC1" ||
        phase > static_cast<unsigned>(Phase::notice) || (!job.branch.empty() && !branch_ref(job.branch))) return false;
    job.starting_head = to_utf8(start);
    job.file = std::move(file);
    job.assets = std::move(assets);
    job.phase = static_cast<Phase>(phase);
    job.operation = cleanup ? Operation::cleanup : Operation::commit;
    if ((!cleanup && !valid_relative(job.file)) || (!job.assets.empty() && !valid_relative(job.assets))) return false;
    job.removed.clear();
    const auto folder = job.assets.generic_wstring();
    while (!(input >> std::ws).eof()) {
        if (!(input >> std::quoted(removed))) return false;
        Path path(removed);
        if (!cleanup || !valid_relative(path) || !is_asset_path(path.generic_wstring(), folder)) return false;
        job.removed.push_back(std::move(path));
    }
    return !cleanup || !job.removed.empty();
}

void GitWorkspace::start_locked(HWND owner) {
    owner_ = owner;
    if (!worker_.joinable()) worker_ = std::thread([this] { run(); });
}

void GitWorkspace::restore(HWND owner, const Path& repository) {
    if (repository.empty()) return;
    const auto directory = journal_directory(repository);
    const auto attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return;
    std::vector<Path> journals;
    std::error_code error;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator entry(directory, error); !error && entry != end; entry.increment(error)) {
        if (entry->path().extension() == L".job") journals.push_back(entry->path());
    }
    std::ranges::sort(journals);
    {
        const std::lock_guard lock(mutex_);
        if (stopping_) return;
        for (auto& path : journals) {
            if (std::ranges::any_of(pending_, [&path](const Job& job) { return job.journal == path; })) continue;
            Job job{repository, {}, {}, Operation::commit, Clock::now()};
            job.journal = std::move(path);
            pending_.push_back(std::move(job));
        }
        if (pending_.empty()) return;
        start_locked(owner);
    }
    wake_.notify_one();
}

bool GitWorkspace::enqueue(HWND owner, Job job) {
    const bool durable = job.operation == Operation::commit || job.operation == Operation::cleanup;
    if (durable) job.branch = saved_branch(job.repository);
    bool persisted = true;
    {
        const std::lock_guard lock(mutex_);
        if (stopping_) return false;
        const auto existing = std::ranges::find_if(pending_, [&job](const Job& next) {
            return next.operation == job.operation &&
                   workspace_name_equal(next.repository.native(), job.repository.native()) &&
                   workspace_name_equal(next.file.native(), job.file.native()) &&
                   workspace_name_equal(next.assets.native(), job.assets.native()) && next.branch == job.branch;
        });
        if (existing == pending_.end() || job.operation == Operation::cleanup) {
            if (durable) {
                job.journal = new_journal(job.repository);
                persisted = write_job(job);
                if (!persisted) job.journal.clear();
            }
            pending_.push_back(std::move(job));
        } else {
            existing->ready = job.ready;
            if (durable && existing->journal.empty()) {
                existing->journal = new_journal(existing->repository);
                persisted = write_job(*existing);
                if (!persisted) existing->journal.clear();
            }
        }
        start_locked(owner);
    }
    wake_.notify_one();
    return persisted;
}

std::vector<GitWorkspace::Result> GitWorkspace::take_results() {
    const std::lock_guard lock(mutex_);
    return std::exchange(results_, {});
}

void GitWorkspace::finish_in_background() {
    {
        const std::lock_guard lock(mutex_);
        owner_ = nullptr;
        stopping_ = true;
        std::erase_if(pending_, [](const Job& job) { return job.operation == Operation::status; });
        results_.clear();
    }
    wake_.notify_one();
}

void GitWorkspace::sync_job(Job& job, Result& result) {
    const auto git = git_executable();
    result.operation = job.operation;
    result.other_staged = job.other_staged;
    const auto checkpoint = [&] {
        if (job.journal.empty() || write_job(job)) return true;
        result.error = journal_error;
        return false;
    };

    if (job.operation == Operation::pull) {
        const auto pulled = run_git(git, job.repository, {L"pull", L"--ff-only", L"--no-rebase", L"--no-autostash"}, 45s);
        if (!pulled.ok()) result.error = pulled.error();
    } else if (job.operation != Operation::status) {
        if (job.phase == Phase::queued || job.phase == Phase::committing) {
            const auto branch = run_git(git, job.repository, {L"symbolic-ref", L"--quiet", L"HEAD"});
            if (job.branch.empty()) {
                result.error = L"保存时无法确定 Git 分支。请检查仓库的 HEAD 状态。";
                return;
            }
            if (!branch.ok() || to_utf16(first_line(branch.text)) != job.branch) {
                result.error = !branch.ok() && (branch.exit_code != 1 || !branch.launch_error.empty())
                    ? branch.error() : L"请切回保存时的分支以恢复提交：" + job.branch.substr(11);
                return;
            }
            const auto head = run_git(git, job.repository, {L"rev-parse", L"--quiet", L"--verify", L"HEAD"});
            if (!head.ok() && (head.exit_code != 1 || !head.launch_error.empty())) {
                result.error = head.error();
                return;
            }
            const auto before = first_line(head.text);
            const bool interrupted_commit = job.phase == Phase::committing && job.starting_head != before;
            if (job.phase == Phase::queued) {
                job.phase = Phase::committing;
                job.starting_head = before;
                if (!checkpoint()) return;
            }
            const auto committed = job.operation == Operation::cleanup
                ? commit_asset_cleanup(git, job.repository, job.assets, job.removed, result)
                : commit_file(git, job.repository, job.file, job.assets, result);
            if (!result.error.empty()) return;
            job.other_staged = job.other_staged || result.other_staged;
            if (committed || interrupted_commit) {
                job.phase = Phase::push;
                if (!checkpoint()) return;
            }
        }
        if (job.phase == Phase::push) {
            result.error = push_branch(git, job.repository, job.branch);
            if (!result.error.empty()) {
                result.operation = Operation::push;
                return;
            }
        }

        result.other_staged = job.other_staged;
        if (job.other_staged) {
            if (job.phase != Phase::notice) {
                job.phase = Phase::notice;
                if (!checkpoint()) return;
            }
            result.notice = job.journal;
        } else if (!job.journal.empty() && !DeleteFileW(job.journal.c_str())) {
            result.error = journal_error;
        }
    }

    if (result.error.empty() || (job.operation == Operation::pull && !git.empty())) {
        const auto status = run_git(git, job.repository, {L"status", L"--porcelain=v1", L"--untracked-files=normal"});
        result.clean = status.ok() && status.text.empty();
        if (!status.ok() && result.error.empty()) result.error = status.error();
    }
}

void GitWorkspace::run() {
    std::unique_lock lock(mutex_);
    for (;;) {
        if (pending_.empty()) {
            if (stopping_) return;
            wake_.wait(lock);
            continue;
        }
        const auto next = std::ranges::min_element(pending_, {}, &Job::ready);
        const auto ready = next->ready;
        if (!stopping_ && ready > Clock::now()) {
            wake_.wait_until(lock, ready);
            continue;
        }
        auto job = std::move(*next);
        pending_.erase(next);
        if (job.operation != Operation::status) active_sync_ = job.repository;
        lock.unlock();

        Result result{job.repository, job.operation, {}};
        std::error_code check;
        if (!std::filesystem::is_directory(job.repository / L".git", check)) {
            result.error = L"找不到仓库的 .git 目录。";
        } else if (job.operation == Operation::status) {
            sync_job(job, result);
        } else if (const auto repository_lock = lock_repository(job.repository)) {
            if (job.journal.empty()) {
                sync_job(job, result);
            } else if (read_job(job)) {
                sync_job(job, result);
            } else if (GetFileAttributesW(job.journal.c_str()) == INVALID_FILE_ATTRIBUTES &&
                       GetLastError() == ERROR_FILE_NOT_FOUND) {
                job.operation = Operation::status;
                sync_job(job, result);
            } else {
                result.error = L"无法读取 Git 待同步任务：" + job.journal.native();
            }
        } else {
            result.error = L"无法取得 Git 同步队列的锁。请检查 .git/zort-sync 目录。";
        }

        lock.lock();
        active_sync_.clear();
        if (!stopping_) {
            results_.push_back(std::move(result));
            if (owner_) PostMessageW(owner_, git_ready_message, 0, 0);
        }
    }
}

}  // namespace zort
