#include "internal.hpp"
#include "source.hpp"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>

namespace kinetik::distribution {
namespace {
using namespace std::literals;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr auto slots = "abc"sv;

// PSS signatures use fresh salt. Re-signing identical metadata does not
// change release identity. Call only after authenticating both envelopes.
bool sameRelease(std::string_view first, std::string_view second)
{
    return first.substr(first.find('\n')) == second.substr(second.find('\n'));
}

bool canResume(const fs::path& receipt, std::string_view incoming)
{
    if (!fs::exists(receipt) || fs::file_size(receipt) != incoming.size()) return false;
    const auto staged = readSmall(receipt, maxEnvelope);
    try {
        (void)authenticate(staged);
    } catch (const std::runtime_error&) {
        // A damaged inactive manifest cannot authorize a partial transfer.
        return false;
    }
    return sameRelease(staged, incoming);
}

bool present(const fs::path& path)
{
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    require(GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND,
            "Cannot inspect installation path");
    return false;
}

void ensureDirectory(const fs::path& path)
{
    if (!present(path)) fs::create_directory(path);
    checkDirectory(path);
}

void replace(const fs::path& root, const fs::path& dest, std::string_view data)
{
    const auto pending = root / "pending";
    if (present(dest)) checkFile(dest);
    if (present(pending)) checkFile(pending);
    const auto output = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    require(output != INVALID_HANDLE_VALUE, "Cannot prepare metadata");
    {
        const Handle file{output, CloseHandle};
        DWORD bytes{};
        require(WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr) &&
                    bytes == data.size() && FlushFileBuffers(file.get()), "Cannot persist metadata");
    }
    require(MoveFileExW(pending.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
            "Activation interrupted");
}

struct State {
    char active{'-'};
    char previous{'-'};
    std::string floor;
};

// An inactive third slot can be resumed without touching either the running
// client or the last known-good version. The highest accepted signed manifest
// remains the update floor, including after an explicit rollback.
class Installation {
public:
    Installation(const fs::path& target, std::string channel, bool create) : channel_{std::move(channel)}
    {
        require(validChannel(channel_), "Invalid channel");
        const auto absolute = fs::absolute(target).lexically_normal();
        require(absolute.root_name().native().size() == 2 && absolute.has_relative_path(),
                "Install in a dedicated local directory");
        auto current = absolute.root_path();
        for (const auto& component : absolute.relative_path()) {
            require(!component.native().contains(L':'), "Invalid installation path");
            current /= component;
            if (create) ensureDirectory(current);
            else checkDirectory(current);
        }
        root_ = current / channel_;
        if (create) ensureDirectory(root_);
        else checkDirectory(root_);
        const auto lockPath = root_ / "install.lock";
        if (present(lockPath)) checkFile(lockPath);
        else require(create && fs::is_empty(root_), "Refusing to adopt a nonempty directory");
        const auto raw = CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        require(raw != INVALID_HANDLE_VALUE, "Installation is busy");
        lock_.reset(raw);

        const auto path = root_ / "state";
        if (present(path)) {
            auto data = readSmall(path, maxEnvelope + 2);
            require(data.size() > 2 && slots.contains(data[0]) && data[0] != data[1] &&
                        (data[1] == '-' || slots.contains(data[1])), "Invalid activation state");
            state_ = State{data[0], data[1], data.substr(2)};
            require(authenticate(state_.floor).channel == channel_, "Invalid channel state");
        } else require(create, "No installed release");
    }

    void printRoot() const
    {
        const auto path = slot(state_.active);
        require(verify(path).channel == channel_, "Invalid installed channel");
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode{};
        if (GetConsoleMode(output, &mode)) {
            const auto line = path.native() + L"\r\n";
            DWORD written{};
            require(WriteConsoleW(output, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) &&
                        written == line.size(), "Cannot print installation path");
            return;
        }
        const auto text = path.u8string();
        std::cout.write(reinterpret_cast<const char*>(text.data()), static_cast<std::streamsize>(text.size()));
        std::cout << '\n';
    }

    void rollback() const
    {
        require(state_.previous != '-', "No previous release");
        const auto old = verify(slot(state_.previous));
        require(old.channel == channel_, "Previous release belongs to another channel");
        activate(state_.previous, state_.active, state_.floor);
        std::cout << "active=" << old.version << '\n';
    }

    void update(const Source& source) const
    {
        const auto incoming = source.manifest(channel_);
        const auto release = authenticate(incoming);
        require(release.channel == channel_, "Feed channel mismatch");
        if (state_.active != '-') {
            const auto floor = authenticate(state_.floor);
            require(release.generation > floor.generation || sameRelease(incoming, state_.floor),
                    "Stale or conflicting release");
        }

        bool reusable = false;
        bool current = false;
        if (state_.active != '-') {
            try {
                const auto active = slot(state_.active);
                checkTree(active);
                reusable = true;
                current = verify(active).channel == channel_;
                if (current && sameRelease(readSmall(active / manifestName, maxEnvelope), incoming)) {
                    std::cout << "current=" << release.version << '\n';
                    return;
                }
            } catch (const std::runtime_error&) {
                // Isolate damaged installations. Every replacement byte must pass verification.
                current = false;
            }
            if (!current) std::cerr << "Active client damaged. Restoring from signed feed.\n";
        }

        // After rollback the newest release may still be intact in the other slot.
        if (state_.previous != '-' && sameRelease(incoming, state_.floor)) {
            bool ready = false;
            try {
                const auto previous = slot(state_.previous);
                ready = verify(previous).channel == channel_ &&
                        sameRelease(readSmall(previous / manifestName, maxEnvelope), incoming);
            } catch (const std::runtime_error&) {
                // Keep the existing slots untouched and rebuild from verified objects.
            }
            if (ready) {
                activate(state_.previous, current ? state_.active : '-', incoming);
                std::cout << "active=" << release.version << " downloaded=0 reused=" << release.files.size()
                          << " resumed=0\n";
                return;
            }
        }

        const char next = *std::ranges::find_if(slots, [&](char s) {
            return s != state_.active && s != state_.previous;
        });
        const auto stage = slot(next);
        ensureDirectory(stage);
        try {
            checkTree(stage);
        } catch (const std::runtime_error&) {
            // The inactive slot may contain foreign files after a repair.
            // Never delete those files or traverse a link. Preserve at most
            // one quarantine per slot and require manual inspection thereafter.
            const auto isolated = root_ / ("quarantine-" + std::string(1, next));
            require(MoveFileW(stage.c_str(), isolated.c_str()), "Cannot isolate damaged inactive slot");
            fs::create_directory(stage);
            checkDirectory(stage);
            std::cerr << "Preserved damaged slot in quarantine-" << next << '\n';
        }
        const auto receipt = stage / manifestName;
        const bool resume = canResume(receipt, incoming);
        replace(root_, receipt, incoming);
        std::size_t reused{}, downloaded{}, resumed{};
        for (const auto& file : release.files) {
            const auto dest = stage / file.path;
            auto parent = stage;
            for (const auto& dir : fs::path{file.path}.parent_path()) {
                parent /= dir;
                ensureDirectory(parent);
            }
            if (matches(dest, file)) {
                ++reused;
                continue;
            }
            if (reusable && matches(slot(state_.active) / file.path, file)) {
                fs::copy_file(slot(state_.active) / file.path, dest, fs::copy_options::overwrite_existing);
                ++reused;
                continue;
            }
            auto offset = resume && present(dest) ? fs::file_size(dest) : 0;
            if (offset >= file.bytes) offset = 0;
            const bool appended = source.download(file, dest, offset);
            if (matches(dest, file)) {
                if (appended) ++resumed;
            } else {
                // A corrupt partial file must not permanently block recovery.
                require(appended, "Downloaded object hash mismatch");
                source.download(file, dest, 0);
                require(matches(dest, file), "Downloaded object hash mismatch");
            }
            ++downloaded;
        }
        require(verify(stage).channel == channel_ && readSmall(receipt, maxEnvelope) == incoming,
                "Final verification failed");
        activate(next, current ? state_.active : state_.previous, incoming);
        std::cout << "active=" << release.version << " downloaded=" << downloaded
                  << " reused=" << reused << " resumed=" << resumed << '\n';
    }

private:
    fs::path slot(char id) const
    {
        require(slots.contains(id), "Bad slot");
        return root_ / std::string(1, id);
    }
    void activate(char active, char previous, const std::string& floor) const
    {
        replace(root_, root_ / "state", std::string{active, previous} + floor);
    }

    std::string channel_;
    fs::path root_;
    State state_;
    Handle lock_{nullptr, CloseHandle};
};

std::string channel(std::wstring_view word)
{
    std::string result;
    for (auto c : word) {
        require(c >= 'a' && c <= 'z', "Invalid channel");
        result += static_cast<char>(c);
    }
    return result;
}
} // namespace
} // namespace kinetik::distribution

int wmain(int argc, wchar_t** argv) try
{
    using namespace kinetik::distribution;
    const std::wstring_view operation = argc > 1 ? argv[1] : L"";
    if (operation == L"layout" && argc == 2) {
        for (auto name : inventory()) std::cout << name << '\n';
    } else if (operation == L"audit" && argc == 3) {
        const auto release = verify(argv[2]);
        std::cout << "verified=" << release.version << " protocol=" << release.protocol << '\n';
    } else if (operation == L"update" && argc == 5) {
        const Source source{argv[4]};
        Installation{argv[2], channel(argv[3]), true}.update(source);
    } else if (operation == L"root" && argc == 4) {
        Installation{argv[2], channel(argv[3]), false}.printRoot();
    } else if (operation == L"rollback" && argc == 4) {
        Installation{argv[2], channel(argv[3]), false}.rollback();
    } else throw std::invalid_argument{"Expected update <root> <channel> <feed>, root <root> <channel>, "
                                       "rollback <root> <channel>, audit <directory> or layout"};
    return EXIT_SUCCESS;
} catch (const std::filesystem::filesystem_error&) {
    std::cerr << "Client filesystem operation failed\n";
    return EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
