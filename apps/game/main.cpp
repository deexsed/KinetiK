#include "controls.h"
#include "session.hpp"
#include "../https/client.hpp"

#include <kinetik/core/file.hpp>
#include <kinetik/release.hpp>
#include <kinetik/serialization/strict_json.hpp>
#include <session_limits.hpp>

#include <windows.h>
#include <shlobj.h>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <thread>

namespace {
using namespace kinetik;
using namespace std::chrono_literals;
using serialization::detail::Json;
namespace fs = std::filesystem;
constexpr UINT responseMessage = WM_APP + 1;
constexpr COLORREF background = RGB(26,34,45), ink = RGB(232,240,245), accent = RGB(88,217,212);
constexpr std::array arenas{"depot","terrasses"};

std::string utf8(std::wstring_view value)
{
    if (value.empty()) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
                                          nullptr,0,nullptr,nullptr);
    std::string out(bytes,'\0');
    if (!bytes || !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
                                       out.data(),bytes,nullptr,nullptr)) throw std::invalid_argument{"UTF-16"};
    return out;
}

std::wstring wide(std::string_view text)
{
    if (text.empty() || text.size()>2048) throw std::invalid_argument{"Text length"};
    std::wstring out(text.size(),L'\0');
    const auto size = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),
                                          out.data(),static_cast<int>(out.size()));
    if (!size) throw std::invalid_argument{"UTF-8"};
    out.resize(size);
    return out;
}

Json readObject(const fs::path& file)
{
    const auto bytes = core::readBoundedFile(file,2,4096);
    if (!bytes) throw std::runtime_error{"Metadata unavailable"};
    return serialization::detail::parseDocument(*bytes,"release metadata");
}

struct TemporaryFailure : std::runtime_error {
    TemporaryFailure() : std::runtime_error{"Temporary service failure"} {}
};

class Api {
    std::string origin_, ca_;
public:
    explicit Api(const fs::path& root) : ca_{utf8((root/L"ca.pem").native())}
    {
        const auto config = readObject(root/L"service.json");
        serialization::detail::requireFields(config,{"origin"},"service");
        origin_ = config.at("origin").get<std::string>();
        if (origin_.contains('\0')) throw std::invalid_argument{"Service"};
    }

    Json post(const char* route, const Json& body, const std::string& token = {}) const
    {
        https::Client request{origin_.c_str(),route,ca_.c_str(),"application/json",256*1024};
        if (!token.empty()) request.bearer(token);
        const auto& response = request.post(body.dump(),8s);
        if (response.code==CURLE_OPERATION_TIMEDOUT || response.code==CURLE_COULDNT_CONNECT ||
            response.code==CURLE_RECV_ERROR || response.code==CURLE_SEND_ERROR ||
            response.code==CURLE_SSL_CONNECT_ERROR || response.code==CURLE_GOT_NOTHING ||
            response.status==503) throw TemporaryFailure{};
        https::checkCurl(response.code);
        request.verifyType("application/json");
        if (response.status == 429) throw std::length_error{"Rate limit"};
        if (response.status == 400) throw std::invalid_argument{"Rejected"};
        if (response.status != 200) throw std::runtime_error{"Service unavailable"};
        return serialization::detail::parseDocument(std::as_bytes(std::span{response.content()}),"service response");
    }
};

struct CrashRecord { char match[36]; DWORD code; };
// The exception path cannot allocate, format strings or perform network I/O.
class CrashRecorder {
    static inline HANDLE file_ = INVALID_HANDLE_VALUE;
    static inline CrashRecord record_{};
    LPTOP_LEVEL_EXCEPTION_FILTER previous_{};
    fs::path path_;
    static LONG WINAPI capture(EXCEPTION_POINTERS* error)
    {
        record_.code = error->ExceptionRecord->ExceptionCode;
        DWORD written{};
        WriteFile(file_,&record_,sizeof(record_),&written,nullptr);
        FlushFileBuffers(file_);
        return EXCEPTION_CONTINUE_SEARCH;
    }
public:
    static fs::path path()
    {
        PWSTR raw{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&raw))) return {};
        const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owner{raw,CoTaskMemFree};
        return fs::path{raw}/L"KinetiK"/L"pending.crash";
    }

    explicit CrashRecorder(const std::string& id)
    {
        if (id.size()!=sizeof(record_.match)) return;
        path_=path();
        std::error_code ec;
        if (path_.empty()) return;
        fs::create_directories(path_.parent_path(),ec);
        if (ec) return;
        file_ = CreateFileW(path_.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return;
        std::copy(id.begin(),id.end(),record_.match);
        previous_=SetUnhandledExceptionFilter(capture);
    }
    ~CrashRecorder()
    {
        if (file_ != INVALID_HANDLE_VALUE) {
            SetUnhandledExceptionFilter(previous_);
            CloseHandle(file_);
            file_=INVALID_HANDLE_VALUE;
            DeleteFileW(path_.c_str());
        }
    }
    CrashRecorder(const CrashRecorder&)=delete;
    CrashRecorder& operator=(const CrashRecorder&)=delete;
};

struct Lobby {
    fs::path root;
    Api api;
    HWND window{};
    HBRUSH brush{CreateSolidBrush(background)};
    HFONT title{};
    std::string token;
    std::jthread worker;
    std::wstring message;
    std::optional<client::Match> match;
    std::string matchId;
    Json shop;
    struct Cosmetic {
        int control;
        const char* id;
        const wchar_t* name;
    };
    static constexpr std::array cosmetics{Cosmetic{ID_PAINT,"paint.cobalt",L"Кобальт"},
                                          Cosmetic{ID_TRAIL,"trail.spark",L"Искры"}};
    struct Offer {
        const char* route{};
        Json request;
        std::wstring label;
    };
    Offer offer(const Cosmetic& cosmetic) const
    {
        const std::wstring name=cosmetic.name;
        if (token.empty() || shop.empty()) return {nullptr,{},name};
        const auto drive=SendDlgItemMessageW(window,ID_CHASSIS,CB_GETCURSEL,0,0)==1 ? "wheeled" : "tracked";
        for (const auto& item : shop.at("items")) {
            if (item.at("id")!=cosmetic.id) continue;
            const auto& state=item.at("state");
            if (state=="owned" || state=="equipped") {
                const auto slot=item.at("kind").get<std::string>();
                if (shop.at("loadouts").at(drive).value(slot,"") == item.at("content").get<std::string>())
                    return {"/v1/unequip",{{"drive",drive},{"slot",slot}},L"Снять · "+name};
                return {"/v1/equip",{{"drive",drive},{"item",cosmetic.id}},L"Применить · "+name};
            }
            for (const auto& entry : shop.at("offers")) {
                if (entry.at("id")!=cosmetic.id || entry.at("currency")!="credits") continue;
                const auto price=entry.at("price").get<std::int64_t>();
                return {entry.at("reasons").empty()?"/v1/buy":nullptr,{{"offer",cosmetic.id}},
                        std::format(L"{} · {} Credits",name,price)};
            }
        }
        return {nullptr,{},name};
    }
    bool busy{}, searching{}, closing{};
    explicit Lobby(const fs::path& folder) : root{folder},api{folder} {}
    ~Lobby()
    {
        if (worker.joinable()) worker.join();
        DeleteObject(brush);
        if (title) DeleteObject(title);
    }

    void controls()
    {
        const bool login = token.empty() && !busy;
        for (int id : {ID_NAME,ID_PASSWORD,ID_SIGNIN,ID_SIGNUP}) EnableWindow(GetDlgItem(window,id),login);
        for (int id : {ID_MAP,ID_JOIN,ID_RELOAD,ID_CHASSIS}) EnableWindow(GetDlgItem(window,id),!token.empty() && !busy);
        for (const auto& item : cosmetics) {
            const auto current=offer(item);
            SetDlgItemTextW(window,item.control,current.label.c_str());
            EnableWindow(GetDlgItem(window,item.control),!busy && current.route);
        }
        ShowWindow(GetDlgItem(window,ID_JOIN),searching ? SW_HIDE : SW_SHOW);
        ShowWindow(GetDlgItem(window,ID_CANCEL_QUEUE),searching ? SW_SHOW : SW_HIDE);
        EnableWindow(GetDlgItem(window,ID_REPORT),!busy);
    }

    bool consent() const { return IsDlgButtonChecked(window,ID_REPORT)==BST_CHECKED; }

    std::wstring profile;
    void refresh()
    {
        const auto data=api.post("/v1/profile",Json::object(),token);
        shop=data.at("shop");
        profile=std::format(L"{}   /   {}   ·   {} XP   ·   {} Credits",
            wide(data.at("nickname").get<std::string>()),
            wide(data.at("progress").at("name").at("ru").get<std::string>()),
            data.at("progress").at("xp").get<std::int64_t>(),data.at("wallet").at("credits").get<std::int64_t>());
        if (matchId.empty()) return;
        message=L"Матч завершён. Итог обрабатывается.";
        for (const auto& reward : data.at("progress").at("history")) {
            if (reward.at("matchId")!=matchId) continue;
            const auto& reason=reward.at("reason");
            if (reason=="inactive") message=L"Матч завершён. Без урона или победы награда не начисляется.";
            else if (reason=="daily_limit") message=L"Матч завершён. Достигнут дневной лимит наград.";
            else message=std::format(L"Матч завершён. +{} XP и +{} Credits за игру.",
                reward.at("xp").get<int>(),reward.at("credits").get<int>());
            break;
        }
    }

    void search(std::stop_token stop, const std::string& map)
    {
        const auto metadata=readObject(root/"maps"/map/"map.json");
        const auto revision=metadata.at("revision").get<std::string>();
        const auto ticket=api.post("/v1/join",{{"map",map},{"revision",revision},
                                              {"protocol",kinetik::contracts::protocolVersion}},token);
        const Json key{{"ticketId",ticket.at("ticketId")}};
        const auto deadline=std::chrono::steady_clock::now()+240s;
        unsigned failures{};
        while (!stop.stop_requested() && std::chrono::steady_clock::now()<deadline) {
            Json result;
            try {
                result=api.post("/v1/poll",key,token);
                failures=0;
            } catch (const TemporaryFailure&) {
                // Only the idempotent heartbeat can be retried without losing the ticket secret.
                if (++failures>4) throw;
                std::this_thread::sleep_for(1s);
                continue;
            }
            if (stop.stop_requested()) break;
            const auto& state=result.at("state");
            if (state=="ready") {
                if (result.at("revision")!=revision || result.at("protocol")!=kinetik::contracts::protocolVersion ||
                    result.at("map")!=map)
                    throw std::runtime_error{"Content mismatch"};
                const auto& seat=result.at("seat");
                if (!seat.is_number_unsigned() || seat==0 || seat>4096) throw std::runtime_error{"Invalid seat"};
                matchId=result.at("matchId").get<std::string>();
                match=client::Match{root,map,revision,result.at("endpoint").get<std::string>(),
                                    result.at("lineup").dump(),ticket.at("secret").get<std::string>(),
                                    seat.get<std::uint32_t>()};
                return;
            }
            if (state!="queued" && state!="starting") break;
            std::this_thread::sleep_for(1s);
        }
        (void)api.post("/v1/cancel",key,token);
        message=stop.stop_requested() ? L"Поиск отменён." : L"Матч не найден. Повторите поиск.";
    }

    void start(const wchar_t* status, bool queue, auto action)
    {
        if (busy) return;
        busy=true;
        searching=queue;
        controls();
        SetDlgItemTextW(window,ID_STATUS,status);
        worker=std::jthread([this,action=std::move(action)](std::stop_token stop) mutable {
            message.clear();
            try { action(stop); }
            catch (const std::invalid_argument&) {
                token.clear();
                profile.clear();
                message=L"Проверьте имя и пароль или войдите заново.";
            } catch (const std::length_error&) { message=L"Слишком много запросов. Подождите минуту."; }
            catch (...) { message=L"Ошибка соединения. Проверьте доступность сервера."; }
            PostMessageW(window,responseMessage,0,0);
        });
    }

    void completed()
    {
        worker.join();
        searching=false;
        busy=false;
        if (closing) { close(); return; }
        controls();
        SetDlgItemTextW(window,ID_STATUS,message.c_str());
        SetDlgItemTextW(window,ID_PROFILE,profile.c_str());
        if (!match) return;
        ShowWindow(window,SW_HIDE);
        const bool diagnostics=consent();
        client::Report report;
        try {
            std::optional<CrashRecorder> crash;
            if (diagnostics) crash.emplace(matchId);
            match->diagnostics=diagnostics;
            report=client::play(*match);
        } catch (...) { report={}; }
        match.reset();
        ShowWindow(window,SW_SHOW);
        start(L"Обновляем результат…",false,[this,report,diagnostics](std::stop_token) {
            if (diagnostics) {
                try {
                    (void)api.post("/v1/report",{{"matchId",matchId},{"kind",report.finished?"frames":"disconnect"},
                        {"frames",report.frames},{"p95Us",report.p95Us},{"code",0}},token);
                } catch (...) { /* Optional diagnostics must not prevent a profile refresh. */ }
            }
            refresh();
            if (!report.finished) {
                matchId.clear();
                message=L"Матч прерван. Проверьте соединение и версию игры.";
            }
        });
    }

    void close()
    {
        closing=true;
        if (busy) { worker.request_stop(); return; }
        if (token.empty()) { EndDialog(window,0); return; }
        start(L"Завершаем сеанс…",false,[this](std::stop_token) {
            (void)api.post("/v1/signout",Json::object(),std::exchange(token,{}));
        });
    }

    void command(int id)
    {
        if (id==IDCANCEL) { close(); return; }
        if (id==ID_CANCEL_QUEUE) { if (searching) worker.request_stop(); return; }
        if (busy) return;
        if (id==ID_CHASSIS) { controls(); return; }
        for (const auto& item : cosmetics) {
            if (id!=item.control) continue;
            auto operation=offer(item);
            if (!operation.route) return;
            if (std::string_view{operation.route}=="/v1/buy" &&
                MessageBoxW(window,operation.label.c_str(),L"Купить за Credits?",MB_YESNO|MB_DEFBUTTON2)!=IDYES) return;
            GUID key{};
            if (FAILED(CoCreateGuid(&key))) throw std::runtime_error{"Operation ID"};
            wchar_t text[39]{};
            if (!StringFromGUID2(key,text,39)) throw std::runtime_error{"Operation ID"};
            auto uuid=utf8({text+1,36});
            std::ranges::transform(uuid,uuid.begin(),[](char c){return c>='A' && c<='F'?char(c+32):c;});
            operation.request["key"]=uuid;
            start(L"Сохраняем…",false,[this,op=std::move(operation)](std::stop_token) {
                const auto result=api.post(op.route,op.request,token);
                refresh();
                message=result.at("ok").get<bool>()?L"Изменения сохранены.":L"Операция недоступна. Профиль обновлён.";
            });
            return;
        }
        if (id==ID_SIGNUP || id==ID_SIGNIN) {
            matchId.clear();
            shop.clear();
            const auto read=[this](int field) {
                std::array<wchar_t,258> buf{};
                const auto length=GetDlgItemTextW(window,field,buf.data(),static_cast<int>(buf.size()));
                return utf8({buf.data(),length});
            };
            Json credentials{{"nickname",read(ID_NAME)},{"password",read(ID_PASSWORD)}};
            SetDlgItemTextW(window,ID_PASSWORD,L"");
            const bool diagnostics=consent();
            start(L"Проверяем аккаунт…",false,[this,id,diagnostics,credentials=std::move(credentials)](std::stop_token) {
                token=api.post(id==ID_SIGNIN?"/v1/signin":"/v1/signup",credentials).at("token").get<std::string>();
                refresh();
                if (diagnostics) {
                    const auto path=CrashRecorder::path();
                    const auto file=core::readBoundedFile(path,sizeof(CrashRecord),sizeof(CrashRecord));
                    if (file) {
                        CrashRecord record{};
                        std::memcpy(&record,file->data(),sizeof(record));
                        try {
                            (void)api.post("/v1/report",{{"matchId",std::string(record.match,36)},{"kind","crash"},
                                {"frames",0},{"p95Us",0},{"code",record.code}},token);
                            DeleteFileW(path.c_str());
                        } catch (...) { /* Keep the bounded report until the next attempt. */ }
                    }
                }
                message=L"Выберите арену и нажмите «Найти матч».";
            });
        } else if (id==ID_JOIN) {
            const auto index=SendDlgItemMessageW(window,ID_MAP,CB_GETCURSEL,0,0);
            const std::string map=arenas.at(static_cast<std::size_t>(index));
            start(L"Ищем игроков с совместимой версией карты…",true,
                  [this,map](std::stop_token stop){search(stop,map);});
        } else if (id==ID_RELOAD) {
            start(L"Обновляем профиль…",false,[this](std::stop_token){refresh();});
        }
    }
};

INT_PTR CALLBACK dialog(HWND window,UINT event,WPARAM w,LPARAM l) try
{
    if (event==WM_INITDIALOG) {
        SetWindowLongPtrW(window,DWLP_USER,l);
        auto& lobby=*reinterpret_cast<Lobby*>(l);
        lobby.window=window;
        lobby.title=CreateFontW(-MulDiv(18,GetDpiForWindow(window),72),0,0,0,FW_BOLD,0,0,0,
                               DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
        SendDlgItemMessageW(window,ID_TITLE,WM_SETFONT,reinterpret_cast<WPARAM>(lobby.title),TRUE);
        for (const auto* map : arenas) {
            const auto name=wide(readObject(lobby.root/"maps"/map/"map.json").at("name").get<std::string>());
            SendDlgItemMessageW(window,ID_MAP,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
        }
        SendDlgItemMessageW(window,ID_MAP,CB_SETCURSEL,0,0);
        for (const auto name : {L"Гусеничная",L"Колёсная"})
            SendDlgItemMessageW(window,ID_CHASSIS,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        SendDlgItemMessageW(window,ID_CHASSIS,CB_SETCURSEL,0,0);
        for (int field : {ID_PASSWORD,ID_NAME}) SendDlgItemMessageW(window,field,EM_SETLIMITTEXT,257,0);
        lobby.controls();
        return TRUE;
    }
    auto* lobby=reinterpret_cast<Lobby*>(GetWindowLongPtrW(window,DWLP_USER));
    if (!lobby) return FALSE;
    switch(event) {
    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: {
        const auto dc=reinterpret_cast<HDC>(w);
        SetBkColor(dc,background);
        SetTextColor(dc,GetDlgCtrlID(reinterpret_cast<HWND>(l))==ID_TITLE?accent:ink);
        return reinterpret_cast<INT_PTR>(lobby->brush);
    }
    case WM_CLOSE: lobby->close(); return TRUE;
    case WM_COMMAND:
        if (LOWORD(w)==ID_CHASSIS && HIWORD(w)!=CBN_SELCHANGE) return FALSE;
        lobby->command(LOWORD(w)); return TRUE;
    case responseMessage: if(lobby->busy) lobby->completed(); return TRUE;
    }
    return FALSE;
} catch (...) { EndDialog(window,-1); return TRUE; }
} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR args,int) try
{
    if (args && *args) throw std::invalid_argument{"Unexpected arguments"};
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring path(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if (!n || n>=path.size()) throw std::runtime_error{"Missing directory"};
    path.resize(n);
    const auto root=fs::path{path}.parent_path();
    const auto release=kinetik::distribution::verify(root);
    if (release.protocol!=kinetik::contracts::protocolVersion) throw std::invalid_argument{"Version mismatch"};
    const kinetik::https::CurlRuntime runtime;
    Lobby lobby{root};
    if (DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_LOGIN),nullptr,dialog,reinterpret_cast<LPARAM>(&lobby))==-1)
        throw std::runtime_error{"Cannot open interface"};
    return EXIT_SUCCESS;
} catch (...) {
    MessageBoxW(nullptr,L"Проверьте установку и целостность файлов через установщик.",L"KinetiK",MB_ICONERROR);
    return EXIT_FAILURE;
}
