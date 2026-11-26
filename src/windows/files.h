#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zort {

struct FileStamp {
    ULONGLONG modified{};
    ULONGLONG length{};
    DWORD volume{};
    DWORD index_high{};
    DWORD index_low{};
    bool operator==(const FileStamp&) const = default;
};

struct FileData {
    std::string bytes;
    FileStamp stamp;
};

struct WorkspaceEntry {
    std::filesystem::path path;
    bool directory;
};

enum class SaveResult { saved, changed, error };

std::optional<FileData> read_file(const std::filesystem::path& path);
std::optional<FileStamp> file_stamp(const std::filesystem::path& path);
SaveResult write_file(const std::filesystem::path& path, std::string_view data,
                      const std::optional<FileStamp>& expected);
std::filesystem::path choose_file(HWND owner, bool save, std::wstring_view initial_name = {});
bool workspace_name_equal(std::wstring_view a, std::wstring_view b);
std::optional<std::filesystem::path> workspace_relative(const std::filesystem::path& root,
                                                        const std::filesystem::path& file);
std::vector<WorkspaceEntry> workspace_entries(const std::filesystem::path& folder);

}  // namespace zort
