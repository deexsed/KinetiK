#pragma once

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace kinetik::client {
struct CrashRecord { char match[36]; DWORD code; };
static_assert(sizeof(CrashRecord)==40);
// The exception path cannot allocate, format strings or perform network I/O.
// The lobby owns a single recorder on the UI thread until the match exits.
class CrashRecorder {
    static inline HANDLE file_ = INVALID_HANDLE_VALUE;
    static inline CrashRecord record_{};
    LPTOP_LEVEL_EXCEPTION_FILTER previous_{};
    bool installed_{};
    std::filesystem::path path_;
    static LONG WINAPI capture(EXCEPTION_POINTERS* error)
    {
        record_.code = error->ExceptionRecord->ExceptionCode;
        DWORD written{};
        WriteFile(file_,&record_,sizeof(record_),&written,nullptr);
        FlushFileBuffers(file_);
        return EXCEPTION_CONTINUE_SEARCH;
    }
public:
    static std::filesystem::path path()
    {
        PWSTR raw{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&raw))) return {};
        const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owner{raw,CoTaskMemFree};
        return std::filesystem::path{raw}/L"KinetiK"/L"pending.crash";
    }

    explicit CrashRecorder(const std::string& id, std::filesystem::path destination=path())
    {
        if (file_ != INVALID_HANDLE_VALUE || id.size()!=sizeof(record_.match)) return;
        path_=std::move(destination);
        std::error_code ec;
        if (path_.empty()) return;
        std::filesystem::create_directories(path_.parent_path(),ec);
        if (ec) return;
        // A forced exit can leave an empty file. Reuse only an empty regular
        // file, without truncating a pending report or following a link.
        file_ = CreateFileW(path_.c_str(),GENERIC_WRITE | FILE_READ_ATTRIBUTES,0,nullptr,OPEN_ALWAYS,
                            FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return;
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file_,&info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow) {
            CloseHandle(file_);
            file_=INVALID_HANDLE_VALUE;
            return;
        }
        std::copy(id.begin(),id.end(),record_.match);
        previous_=SetUnhandledExceptionFilter(capture);
        installed_=true;
    }
    ~CrashRecorder()
    {
        if (installed_) {
            SetUnhandledExceptionFilter(previous_);
            CloseHandle(file_);
            file_=INVALID_HANDLE_VALUE;
            DeleteFileW(path_.c_str());
        }
    }
    CrashRecorder(const CrashRecorder&)=delete;
    CrashRecorder& operator=(const CrashRecorder&)=delete;
};

} // namespace kinetik::client
