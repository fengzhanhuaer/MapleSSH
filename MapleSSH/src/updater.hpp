#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace maple {

struct SemVer {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
    auto operator<=>(const SemVer&) const = default;
    std::string ToString() const;
};

struct ReleaseInfo {
    bool found = false;
    bool update_available = false;
    std::string current_version;
    std::string latest_version;
    std::string tag_name;
    std::string title;
    std::string html_url;
    std::string published_at;
    std::string notes;
    std::string exe_url;
    std::uint64_t exe_size = 0;
    std::string sha256_url;
};

using UpdateProgressCallback = std::function<void(std::uint64_t downloaded, std::uint64_t total, std::string_view stage)>;

std::string AppVersion();
std::string GitHubRepository();
std::filesystem::path ExecutablePath();

std::optional<SemVer> ParseSemVer(std::string_view text);
std::optional<SemVer> ParseMapleSshTag(std::string_view tag);
std::string ParseSha256Checksum(std::string_view text, std::string_view expected_filename = "MapleSSH.exe");
bool IsTrustedGitHubUrl(std::string_view url);
ReleaseInfo SelectLatestRelease(std::string_view releases_json, std::string_view current_version = AppVersion());
void ValidatePortablePeHeader(std::span<const std::uint8_t> header, std::uint64_t total_size);

ReleaseInfo CheckGitHubUpdate(std::stop_token stop, std::string_view current_version = AppVersion());
std::filesystem::path DownloadVerifiedUpdate(const ReleaseInfo& release, const std::filesystem::path& target_exe,
    std::stop_token stop, const UpdateProgressCallback& on_progress = {});
void ReplaceExecutableAtomically(const std::filesystem::path& target_exe, const std::filesystem::path& staged_exe);
void CleanupOldExecutables(const std::filesystem::path& target_exe) noexcept;

}
