#include "crash_recorder.hpp"

#include <fstream>
#include <string_view>

namespace fs = std::filesystem;
using namespace kinetik::client;
constexpr char match[] = "c86fc86d-63eb-4638-b6b3-243db162e448";
constexpr DWORD code = 0xe0000104;
constexpr auto seat = kinetik::contracts::maxSeatId;

int wmain(int argc, wchar_t** argv) try
{
    if (argc!=2) return 1;
    const auto root=fs::current_path()/L"Диагностика игры";
    const auto path=root/L"pending.crash";
    const std::wstring_view action=argv[1];
    if (action==L"prepare") {
        fs::create_directories(root);
        if (fs::exists(path)) return 2;
        std::ofstream{path,std::ios::binary};
        {
            CrashRecorder record{match,seat,path};
            CrashRecorder nested{match,1,path};
        }
        if (fs::exists(path)) return 3;
        return 0;
    }
    if (action==L"exception") {
        SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
        CrashRecorder record{match,seat,path};
        RaiseException(code,EXCEPTION_NONCONTINUABLE,0,nullptr);
        return 4;
    }
    if (action!=L"check" || fs::file_size(path)!=sizeof(CrashRecord)) return 5;
    {
        CrashRecorder pending{match,1,path};
    }
    {
        CrashRecord report{};
        std::ifstream stream{path,std::ios::binary};
        if (!stream.read(reinterpret_cast<char*>(&report),sizeof(report)) ||
            report.code!=code || report.seat!=seat || std::string_view{report.match,sizeof(report.match)}!=match) return 6;
    }
    int sends{};
    auto send=[&](const CrashRecord& report) {
        ++sends;
        if (report.code!=code || report.seat!=seat || std::string_view{report.match,sizeof(report.match)}!=match)
            throw std::runtime_error{"Wrong crash data"};
        if (DeleteFileW(path.c_str())) throw std::runtime_error{"File not held exclusively"};
        return sends==3;
    };
    const auto alias=root/L"hardlink";
    fs::create_hard_link(path,alias);
    CrashRecorder::sendPending(send,path);
    if (sends || !fs::exists(path)) return 8;
    fs::remove(alias);
    CrashRecorder::sendPending(send,path);
    if (sends!=1 || !fs::exists(path)) return 9;
    struct Offline {};
    try {
        CrashRecorder::sendPending([&](const CrashRecord& report)->bool {
            send(report);
            throw Offline{};
        },path);
        return 10;
    } catch (const Offline&) {}
    if (sends!=2 || !fs::exists(path)) return 11;
    CrashRecorder::sendPending(send,path);
    CrashRecorder::sendPending(send,path);
    if (sends!=3 || fs::exists(path)) return 12;
    for (const auto size : {0,1,40,43,45}) {
        std::ofstream{path,std::ios::binary} << std::string(size,'x');
        CrashRecorder::sendPending(send,path);
        if (sends!=3 || fs::exists(path)) return 13;
    }
    for (const auto invalid : {0u, seat+1, seat}) {
        CrashRecord report{};
        std::copy_n(match,sizeof(report.match),report.match);
        report.code=code;
        report.seat=invalid;
        if (invalid==seat) report.match[0]='x';
        else {
            CrashRecorder rejected{match,invalid,path};
            if (fs::exists(path)) return 14;
        }
        std::ofstream{path,std::ios::binary}.write(reinterpret_cast<const char*>(&report),sizeof(report));
        CrashRecorder::sendPending(send,path);
        if (sends!=3 || fs::exists(path)) return 15;
    }
    fs::remove(root);
    return 0;
} catch (...) { return 7; }
