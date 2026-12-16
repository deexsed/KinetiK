#pragma once

#include "crash_recorder.hpp"
#include "../https/client.hpp"

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/strict_json.hpp>

namespace kinetik::client {
using serialization::detail::Json;
namespace fs = std::filesystem;

inline std::string utf8(std::wstring_view value)
{
    if (value.empty()) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
                                          nullptr,0,nullptr,nullptr);
    std::string out(bytes,'\0');
    if (!bytes || !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
                                       out.data(),bytes,nullptr,nullptr)) throw std::invalid_argument{"UTF-16"};
    return out;
}

inline Json readObject(const fs::path& file)
{
    const auto bytes = core::readBoundedFile(file,2,4096);
    if (!bytes) throw std::runtime_error{"Metadata unavailable"};
    return serialization::detail::parseDocument(*bytes,"release metadata");
}

struct ActiveAssignment {};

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
        https::Client request{origin_.c_str(),route,ca_.c_str(),"application/json",256*1024,
                              https::ConnectTimeout::accounts};
        if (!token.empty()) request.bearer(token);
        const auto& response = request.post(body.dump(),std::chrono::seconds{8});
        if (response.code==CURLE_OPERATION_TIMEDOUT || response.code==CURLE_COULDNT_CONNECT ||
            response.code==CURLE_RECV_ERROR || response.code==CURLE_SEND_ERROR ||
            response.code==CURLE_SSL_CONNECT_ERROR || response.code==CURLE_GOT_NOTHING ||
            response.status==503) throw TemporaryFailure{};
        https::checkCurl(response.code);
        request.verifyType("application/json");
        if (response.status == 409) throw ActiveAssignment{};
        if (response.status == 429) throw std::length_error{"Rate limit"};
        if (response.status == 400) throw std::invalid_argument{"Rejected"};
        if (response.status != 200) throw std::runtime_error{"Service unavailable"};
        return serialization::detail::parseDocument(std::as_bytes(std::span{response.content()}),"service response");
    }

    bool reportCrash(const CrashRecord& record, const std::string& token) const
    {
        return post("/v1/report",{{"matchId",std::string(record.match,sizeof(record.match))},
            {"kind","crash"},{"frames",0},{"p95Us",0},{"code",record.code},{"seat",record.seat}},token)
            .at("acknowledged").get<bool>();
    }
};

} // namespace kinetik::client
