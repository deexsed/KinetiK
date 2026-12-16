#pragma once

#include <windows.h>
#include <shlobj.h>
#include <kinetik/core/uuid.hpp>
#include <session_limits.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace kinetik::client {
struct CrashRecord { char match[36]; DWORD code; std::uint32_t seat; };
static_assert(sizeof(CrashRecord)==44);
// The exception path cannot allocate, format strings or perform network I/O.
// The lobby owns a single recorder on the UI thread until the match exits.
class CrashRecorder {
    static inline HANDLE file_ = INVALID_HANDLE_VALUE;
    static inline CrashRecord record_{};
    LPTOP_LEVEL_EXCEPTION_FILTER previous_{};
    bool installed_{};
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle owner_{nullptr, CloseHandle};

    static Handle open(const std::filesystem::path& path, bool create, std::uint64_t& size)
    {
        Handle file{nullptr, CloseHandle};
        if (path.empty()) return file;
        const auto directory=CreateFileW(path.parent_path().c_str(),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        if (directory==INVALID_HANDLE_VALUE) return file;
        const Handle parent{directory,CloseHandle};
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(directory,&info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return file;
        const auto raw=CreateFileW(path.c_str(),DELETE | FILE_READ_ATTRIBUTES | (create ? GENERIC_WRITE : GENERIC_READ),
            0,nullptr,create ? OPEN_ALWAYS : OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (raw==INVALID_HANDLE_VALUE) return file;
        file.reset(raw);
        if (GetFileType(raw)!=FILE_TYPE_DISK || !GetFileInformationByHandle(raw,&info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            info.nNumberOfLinks!=1) {
            file.reset();
            return file;
        }
        size=(std::uint64_t{info.nFileSizeHigh}<<32) | info.nFileSizeLow;
        return file;
    }
    static void discard(HANDLE file)
    {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition));
    }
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

    // Keep exclusive ownership through acknowledgement. A failed request or a
    // different account must leave the report available for a later login.
    static void sendPending(auto&& send, const std::filesystem::path& source=path())
    {
        std::uint64_t size{};
        const auto file=open(source,false,size);
        if (!file) return;
        CrashRecord record{};
        if (size!=sizeof(record)) {
            discard(file.get());
            return;
        }
        DWORD read{};
        if (!ReadFile(file.get(),&record,sizeof(record),&read,nullptr) || read!=sizeof(record)) return;
        if (!record.seat || record.seat > contracts::maxSeatId) {
            discard(file.get());
            return;
        }
        try {
            (void)core::parseUuid({record.match,sizeof(record.match)});
        } catch (const std::runtime_error&) {
            discard(file.get());
            return;
        }
        if (send(std::as_const(record))) discard(file.get());
    }

    CrashRecorder(const std::string& id, std::uint32_t seat, const std::filesystem::path& destination=path())
    {
        if (file_ != INVALID_HANDLE_VALUE || id.size()!=sizeof(record_.match) ||
            !seat || seat > contracts::maxSeatId) return;
        std::error_code ec;
        if (destination.empty()) return;
        std::filesystem::create_directories(destination.parent_path(),ec);
        if (ec) return;
        // A forced exit can leave an empty file. Reuse only an empty regular
        // file, without truncating a pending report or following a link.
        std::uint64_t size{};
        auto file=open(destination,true,size);
        if (!file || size) return;
        owner_=std::move(file);
        file_=owner_.get();
        std::copy(id.begin(),id.end(),record_.match);
        record_.seat=seat;
        previous_=SetUnhandledExceptionFilter(capture);
        installed_=true;
    }
    ~CrashRecorder()
    {
        if (installed_) {
            SetUnhandledExceptionFilter(previous_);
            discard(file_);
            file_=INVALID_HANDLE_VALUE;
        }
    }
    CrashRecorder(const CrashRecorder&)=delete;
    CrashRecorder& operator=(const CrashRecorder&)=delete;
};

} // namespace kinetik::client
