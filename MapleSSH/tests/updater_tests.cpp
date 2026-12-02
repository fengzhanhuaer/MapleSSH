#include "updater.hpp"
#include "crypto.hpp"
#include "storage.hpp"
#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace maple;

namespace {
void Require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

template <class Fn>
void Rejects(Fn fn, const char* msg) {
    bool threw = false;
    try { fn(); } catch (const std::exception&) { threw = true; }
    Require(threw, msg);
}
}

int main() {
    try {
        Require(ParseSemVer("0.2.0").has_value(), "0.2.0 should parse");
        Require(*ParseSemVer("1.10.3") > *ParseSemVer("1.2.99"), "semver numeric ordering");
        Require(!ParseSemVer("01.0.0").has_value(), "leading zero rejected");
        Require(!ParseSemVer("1.0.0-beta").has_value(), "prerelease rejected");
        Require(ParseMapleSshTag("maplessh-v0.2.5") == SemVer{0, 2, 5}, "tag parse");
        Require(!ParseMapleSshTag("maplestore-v1.0.0").has_value(), "maplestore tag ignored");

        const std::string expected_hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        Require(ParseSha256Checksum(expected_hash + "  MapleSSH.exe\n") == expected_hash, "linux sha256sum format");
        Require(ParseSha256Checksum("0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef *MapleSSH.exe\r\n") == expected_hash, "binary mode sha256 format");
        Rejects([&] { ParseSha256Checksum(expected_hash + "  other.exe\n"); }, "mismatched filename rejected");
        Rejects([] { ParseSha256Checksum("not-a-valid-sha256  MapleSSH.exe\n"); }, "invalid hex rejected");

        Require(IsTrustedGitHubUrl("https://api.github.com/repos/fengzhanhuaer/MapleSSH/releases"), "api.github.com trusted");
        Require(IsTrustedGitHubUrl("https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.2.0/MapleSSH.exe"), "github.com trusted");
        Require(!IsTrustedGitHubUrl("http://github.com/fengzhanhuaer/MapleSSH/releases"), "http rejected");
        Require(!IsTrustedGitHubUrl("https://evil.example.com/MapleSSH.exe"), "untrusted domain rejected");

        const char* releases_json = R"JSON([
            {
                "tag_name": "maplestore-v9.9.9",
                "draft": false,
                "prerelease": false,
                "assets": [
                    {"name": "MapleSSH.exe", "size": 1048576, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplestore-v9.9.9/MapleSSH.exe"},
                    {"name": "MapleSSH.exe.sha256", "size": 80, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplestore-v9.9.9/MapleSSH.exe.sha256"}
                ]
            },
            {
                "tag_name": "maplessh-v0.3.0",
                "draft": true,
                "prerelease": false,
                "assets": [
                    {"name": "MapleSSH.exe", "size": 1048576, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.3.0/MapleSSH.exe"},
                    {"name": "MapleSSH.exe.sha256", "size": 80, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.3.0/MapleSSH.exe.sha256"}
                ]
            },
            {
                "tag_name": "maplessh-v0.2.4",
                "name": "MapleSSH 0.2.4",
                "html_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/tag/maplessh-v0.2.4",
                "published_at": "2026-12-02T08:00:00Z",
                "body": "Bug fixes and monitoring improvements",
                "draft": false,
                "prerelease": false,
                "assets": [
                    {"name": "MapleSSH.exe", "size": 12582912, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.2.4/MapleSSH.exe"},
                    {"name": "MapleSSH.exe.sha256", "size": 80, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.2.4/MapleSSH.exe.sha256"}
                ]
            },
            {
                "tag_name": "maplessh-v0.2.1",
                "draft": false,
                "prerelease": false,
                "assets": [
                    {"name": "MapleSSH.exe", "size": 12000000, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.2.1/MapleSSH.exe"},
                    {"name": "MapleSSH.exe.sha256", "size": 80, "browser_download_url": "https://github.com/fengzhanhuaer/MapleSSH/releases/download/maplessh-v0.2.1/MapleSSH.exe.sha256"}
                ]
            }
        ])JSON";

        const auto selected = SelectLatestRelease(releases_json, "0.2.0");
        Require(selected.found && selected.update_available, "should detect 0.2.4 > 0.2.0");
        Require(selected.latest_version == "0.2.4", "highest non-draft maplessh-v* chosen");
        const auto up_to_date = SelectLatestRelease(releases_json, "0.2.4");
        Require(up_to_date.found && !up_to_date.update_available, "equal version not marked update");

        std::array<std::uint8_t, 512> pe{};
        pe[0] = 'M'; pe[1] = 'Z';
        const std::uint32_t pe_off = 0x80;
        std::memcpy(pe.data() + 0x3C, &pe_off, sizeof(pe_off));
        pe[pe_off] = 'P'; pe[pe_off + 1] = 'E'; pe[pe_off + 2] = 0; pe[pe_off + 3] = 0;
        const std::uint16_t amd64 = 0x8664;
        std::memcpy(pe.data() + pe_off + 4, &amd64, sizeof(amd64));
        ValidatePortablePeHeader(pe, 1024 * 1024);
        Rejects([&] { ValidatePortablePeHeader(pe, 1024); }, "tiny exe rejected");

        const auto dir = std::filesystem::temp_directory_path() / ("maplessh-updater-test-" + RandomId());
        std::filesystem::create_directories(dir);
        struct Cleanup { std::filesystem::path p; ~Cleanup() { std::error_code ec; std::filesystem::remove_all(p, ec); } } cleanup{dir};
        const auto target = dir / "MapleSSH.exe";
        const auto staged = dir / "MapleSSH.exe.update-test.tmp";
        const Bytes old_bytes{'o', 'l', 'd'};
        const Bytes new_bytes{'n', 'e', 'w'};
        WriteAtomic(target, old_bytes);
        WriteAtomic(staged, new_bytes);
        ReplaceExecutableAtomically(target, staged);
        Require(ReadBytes(target) == new_bytes, "atomic swap wrote new bytes");
        Require(std::filesystem::exists(dir / "MapleSSH.exe.old"), "backup .old created");
        CleanupOldExecutables(target);
        Require(!std::filesystem::exists(dir / "MapleSSH.exe.old"), "cleanup removed .old");

        std::cout << "updater_tests PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
