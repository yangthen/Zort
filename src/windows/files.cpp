#include "windows/files.h"

#include <commdlg.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <vector>

namespace zort {
namespace {

struct CloseFile {
    void operator()(void* handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseFile>;

Handle open_file(const std::filesystem::path& path, DWORD access, DWORD sharing, DWORD disposition) {
    const auto handle = CreateFileW(path.c_str(), access, sharing, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    return Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

std::optional<FileStamp> stamp(HANDLE handle) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
    const auto modified = (static_cast<ULONGLONG>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                          info.ftLastWriteTime.dwLowDateTime;
    const auto bytes = (static_cast<ULONGLONG>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return FileStamp{modified, bytes, info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
}

constexpr DWORD shared = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr DWORD chunk = 1024 * 1024;

}  // namespace

std::optional<FileData> read_file(const std::filesystem::path& path) {
    const auto file = open_file(path, GENERIC_READ, shared, OPEN_EXISTING);
    if (!file) return {};
    const auto identity = stamp(file.get());
    if (!identity || identity->length > std::string{}.max_size()) return {};

    FileData result{std::string(static_cast<std::size_t>(identity->length), '\0'), *identity};
    for (std::size_t at = 0; at < result.bytes.size();) {
        DWORD count{};
        const auto bytes = static_cast<DWORD>(std::min<std::size_t>(chunk, result.bytes.size() - at));
        if (!ReadFile(file.get(), result.bytes.data() + at, bytes, &count, nullptr) || count == 0) return {};
        at += count;
    }
    if (stamp(file.get()) != identity || file_stamp(path) != identity) return {};
    return result;
}

std::optional<FileStamp> file_stamp(const std::filesystem::path& path) {
    const auto file = open_file(path, FILE_READ_ATTRIBUTES, shared, OPEN_EXISTING);
    return file ? stamp(file.get()) : std::nullopt;
}

SaveResult write_file(const std::filesystem::path& path, std::string_view data,
                      const std::optional<FileStamp>& expected) {
    if (file_stamp(path) != expected) return SaveResult::changed;
    const auto name = L".zort-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    std::filesystem::path temp;
    Handle output;
    for (unsigned attempt = 0; attempt < 16 && !output; ++attempt) {
        temp = path.parent_path() / (name + L"-" + std::to_wstring(attempt) + L".tmp");
        output = open_file(temp, GENERIC_WRITE, 0, CREATE_NEW);
        if (!output && GetLastError() != ERROR_FILE_EXISTS) return SaveResult::error;
    }
    if (!output) return SaveResult::error;

    bool complete = true;
    while (!data.empty()) {
        DWORD written{};
        const auto bytes = static_cast<DWORD>(std::min<std::size_t>(chunk, data.size()));
        if (!WriteFile(output.get(), data.data(), bytes, &written, nullptr) || written == 0) {
            complete = false;
            break;
        }
        data.remove_prefix(written);
    }
    complete = complete && FlushFileBuffers(output.get());
    output.reset();

    SaveResult result = SaveResult::error;
    if (complete) {
        if (file_stamp(path) != expected) {
            result = SaveResult::changed;
        } else if (expected ? ReplaceFileW(path.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr)
                            : MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
            result = SaveResult::saved;
        }
    }
    if (result != SaveResult::saved) DeleteFileW(temp.c_str());
    return result;
}

std::filesystem::path choose_file(HWND owner, bool save, std::wstring_view initial_name) {
    std::vector<wchar_t> name(32768);
    initial_name.copy(name.data(), std::min(initial_name.size(), name.size() - 1));
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"Markdown (*.md;*.markdown)\0*.md;*.markdown\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = name.data();
    dialog.nMaxFile = static_cast<DWORD>(name.size());
    dialog.lpstrDefExt = L"md";
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
                   (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const bool found = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
    return found ? std::filesystem::path(name.data()) : std::filesystem::path{};
}

}  // namespace zort
