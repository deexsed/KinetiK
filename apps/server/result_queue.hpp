#pragma once

#include "match_result.hpp"

#include <filesystem>
#include <memory>
#include <optional>

struct sqlite3;

namespace kinetik::server {

// One owner thread per handle. Processes may share a dedicated local database.
// Methods throw on invalid records, storage failures and conflicting match IDs.
class ResultQueue final {
public:
    enum class Access { readWrite, readOnly, existing };
    explicit ResultQueue(const std::filesystem::path& file, Access access = Access::readWrite);
    // False means the same result is already pending. Commit precedes return.
    [[nodiscard]] bool enqueue(const MatchResult& result);
    // Reading never claims or removes a record. Retry with the same match ID.
    [[nodiscard]] std::optional<MatchResult> next() const;
    // Only call after the backend confirms the exact payload. False if absent or different.
    [[nodiscard]] bool acknowledge(const MatchResult& result);

private:
    struct Close {
        void operator()(sqlite3*) const noexcept;
    };
    std::unique_ptr<sqlite3, Close> db_;
};

// Random UUID v4 for one local test session. Not a credential.
[[nodiscard]] core::Uuid newMatchId();

} // namespace kinetik::server
