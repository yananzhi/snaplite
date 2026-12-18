#pragma once

#include <windows.h>
#include <objbase.h>
#include <winternl.h>
#include <bit>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace snap::output {

// The only name subject to deletion belongs to the CREATE_NEW handle. No
// directory sweep, name-based cleanup or recovery log is needed after a crash.
class AtomicFile {
    HANDLE file = INVALID_HANDLE_VALUE;
    std::wstring target;
    size_t leaf{};
    bool replace;

    // NT's FILE_LINK_INFORMATION (class 11) has the same prefix as
    // FILE_RENAME_INFO. The Win32 CreateHardLink API cannot replace a target.
    // Publish the second name atomically; closing the original handle will
    // remove only its private temporary name, even if the process dies now.
    bool publishLink() {
        DWORD flags{};
        if (!GetVolumeInformationByHandleW(file, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) ||
            !(flags & FILE_SUPPORTS_HARD_LINKS)) return false;
        using SetInfo = NTSTATUS (NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
        auto set = std::bit_cast<SetInfo>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                       "NtSetInformationFile"));
        if (!set) return false;
        auto data = destination(target.substr(leaf));
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(data.data());
        HANDLE dir = CreateFileW(target.substr(0, leaf).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (dir == INVALID_HANDLE_VALUE) return false;
        info->RootDirectory = dir;
        IO_STATUS_BLOCK result{};
        const auto status = set(file, &result, info, static_cast<ULONG>(data.size()), 11);
        CloseHandle(dir);
        if (status == 0) return true;
        // Do not retry a sharing violation, read-only file or permission error.
        if (status == static_cast<NTSTATUS>(0xc00000bb) || // STATUS_NOT_SUPPORTED
            status == static_cast<NTSTATUS>(0xc0000010)) return false; // STATUS_INVALID_DEVICE_REQUEST
        throw std::runtime_error("could not publish output link");
    }

    std::vector<BYTE> destination(const std::wstring& name) const {
        const auto bytes = static_cast<DWORD>(name.size() * sizeof(wchar_t));
        std::vector<BYTE> data(sizeof(FILE_RENAME_INFO) + bytes);
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(data.data());
        info->ReplaceIfExists = replace;
        info->FileNameLength = bytes;
        std::memcpy(info->FileName, name.data(), bytes);
        return data;
    }

public:
    explicit AtomicFile(const std::wstring& path,bool overwrite=true):replace(overwrite) {
        wchar_t* name = nullptr;
        target.resize(32768);
        DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(target.size()),
                                         target.data(), &name);
        if (!length || length >= target.size() || !name || !*name || wcschr(name, L':'))
            throw std::runtime_error("invalid output path");
        leaf = static_cast<size_t>(name - target.data());
        target.resize(length);
        GUID id{};
        wchar_t suffix[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, 40))
            throw std::runtime_error("temporary file identifier");
        auto temp = target.substr(0, leaf) + L".LightSnap-" + suffix + L".tmp";
        file = CreateFileW(temp.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                           FILE_FLAG_DELETE_ON_CLOSE | FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("create temporary file");
    }
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    ~AtomicFile() { CloseHandle(file); }
    HANDLE handle() const noexcept { return file; }

    void commit() {
        if (!FlushFileBuffers(file)) throw std::runtime_error("flush output");
        if (publishLink()) return;

        // FAT and some network volumes lack hard links. Cancel delete-on-close
        // only after the entire image is durable. A crash between these two
        // calls can leave a complete temporary file, never a partial target.
        auto data = destination(target);
        FILE_DISPOSITION_INFO_EX cancel{FILE_DISPOSITION_FLAG_ON_CLOSE};
        if (!SetFileInformationByHandle(file, FileDispositionInfoEx, &cancel, sizeof(cancel)))
            throw std::runtime_error("prepare output rename");
        if (!SetFileInformationByHandle(file, FileRenameInfo, data.data(), static_cast<DWORD>(data.size()))) {
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
            throw std::runtime_error("rename output");
        }
    }
};

inline void saveBytes(const std::wstring& path, const void* data, size_t bytes) {
    if (!data || !bytes || bytes > MAXDWORD) throw std::runtime_error("invalid output size");
    AtomicFile file(path);
    DWORD written = 0;
    if (!WriteFile(file.handle(), data, static_cast<DWORD>(bytes), &written, nullptr) || written != bytes)
        throw std::runtime_error("short output write");
    file.commit();
}
} // namespace snap::output
