#pragma once

#include <string>
#include <string_view>

namespace kinetik::backend {
// Blocking HTTPS service on a separate port. No internal routes.
int serveAccounts(const char* address, unsigned short port, const char* certificate, const char* key);

// Trusted local operator only. Consumes one-use tickets atomically and
// produces a public lineup and a private admission manifest for the server.
[[nodiscard]] std::string prepareMatch(std::string_view input);
} // namespace kinetik::backend
