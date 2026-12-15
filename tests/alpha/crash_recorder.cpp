#include "crash_recorder.hpp"

#include <fstream>
#include <string_view>

namespace fs = std::filesystem;
using namespace kinetik::client;
constexpr char match[] = "c86fc86d-63eb-4638-b6b3-243db162e448";
constexpr DWORD code = 0xe0000104;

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
            CrashRecorder record{match,path};
            CrashRecorder nested{match,path};
        }
        if (fs::exists(path)) return 3;
        return 0;
    }
    if (action==L"exception") {
        SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
        CrashRecorder record{match,path};
        RaiseException(code,EXCEPTION_NONCONTINUABLE,0,nullptr);
        return 4;
    }
    if (action!=L"check" || fs::file_size(path)!=sizeof(CrashRecord)) return 5;
    {
        CrashRecorder pending{match,path};
    }
    {
        CrashRecord report{};
        std::ifstream stream{path,std::ios::binary};
        if (!stream.read(reinterpret_cast<char*>(&report),sizeof(report)) ||
            report.code!=code || std::string_view{report.match,sizeof(report.match)}!=match) return 6;
    }
    fs::remove(path);
    fs::remove(root);
    return 0;
} catch (...) { return 7; }
