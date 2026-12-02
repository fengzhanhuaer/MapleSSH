#include "updater.hpp"
#include "crypto.hpp"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstring>
#include <memory>
#include <stdexcept>

#ifndef MAPLE_APP_VERSION
#define MAPLE_APP_VERSION "0.2.0"
#endif

#ifndef MAPLE_GITHUB_REPO
#define MAPLE_GITHUB_REPO "fengzhanhuaer/MapleSSH"
#endif

namespace maple {
namespace {

constexpr std::uint64_t MinExeBytes = 64 * 1024;
constexpr std::uint64_t MaxExeBytes = 160ULL * 1024 * 1024;

struct WinHttpCloser {
    void operator()(void* handle) const noexcept {
        if (handle) WinHttpCloseHandle(handle);
    }
};
using HttpHandle = std::unique_ptr<void, WinHttpCloser>;

std::wstring ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) throw std::runtime_error("无效的 UTF-8 URL 或字符串");
    std::wstring wide(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(), count);
    return wide;
}

std::string LowerAscii(std::string_view input) {
    std::string result(input);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

std::string HexDigest(std::span<const unsigned char> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0F]);
    }
    return out;
}

struct CrackedHttpsUrl {
    std::wstring host;
    std::wstring path_and_query;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
};

CrackedHttpsUrl CrackHttpsUrl(std::string_view url) {
    if (url.empty() || url.size() > 8192 || url.find_first_of("\r\n\t ") != std::string_view::npos) {
        throw std::runtime_error("更新地址格式无效");
    }
    const auto wide = ToWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS || !parts.dwHostNameLength ||
        parts.dwUserNameLength || parts.dwPasswordLength) {
        throw std::runtime_error("更新地址必须使用受信任的 HTTPS 链接");
    }
    CrackedHttpsUrl result;
    result.host.assign(parts.lpszHostName, parts.dwHostNameLength);
    result.port = parts.nPort;
    result.path_and_query.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) {
        result.path_and_query.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }
    if (result.path_and_query.empty()) result.path_and_query = L"/";
    return result;
}

void CheckStop(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("已取消检查或下载更新");
}

HttpHandle OpenGitHubGetRequest(HttpHandle& session, HttpHandle& connection, std::string_view url, const wchar_t* accept_header) {
    if (!IsTrustedGitHubUrl(url)) {
        throw std::runtime_error("拒绝访问非 GitHub 官方域名的更新地址");
    }
    const auto target = CrackHttpsUrl(url);
    const auto agent = ToWide("MapleSSH/" + AppVersion());
    session.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) throw std::runtime_error("无法初始化 WinHTTP 网络组件");
    WinHttpSetTimeouts(session.get(), 12000, 15000, 20000, 30000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

    connection.reset(WinHttpConnect(session.get(), target.host.c_str(), target.port, 0));
    if (!connection) throw std::runtime_error("无法连接到 GitHub 服务器");

    HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", target.path_and_query.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) throw std::runtime_error("无法创建 HTTPS 请求");

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    std::wstring headers = std::wstring(L"Accept: ") + accept_header + L"\r\n";
    if (_wcsicmp(target.host.c_str(), L"api.github.com") == 0) {
        headers += L"X-GitHub-Api-Version: 2022-11-28\r\n";
    }
    if (!WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        throw std::runtime_error("连接 GitHub 失败，请检查网络连接或系统代理设置");
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
        throw std::runtime_error("无法读取 GitHub HTTP 响应状态");
    }
    if (status == 403 || status == 429) {
        throw std::runtime_error("GitHub API 访问频率受限（HTTP " + std::to_string(status) + "），请稍后再试");
    }
    if (status == 404) {
        throw std::runtime_error("未找到 GitHub 仓库或发布资源（HTTP 404）");
    }
    if (status != 200) {
        throw std::runtime_error("GitHub 返回异常状态（HTTP " + std::to_string(status) + "）");
    }
    return request;
}

std::string DownloadSmallText(std::string_view url, const wchar_t* accept_header, std::size_t max_bytes, std::stop_token stop) {
    CheckStop(stop);
    HttpHandle session, connection;
    auto request = OpenGitHubGetRequest(session, connection, url, accept_header);
    std::string body;
    std::array<char, 16384> buffer{};
    for (;;) {
        CheckStop(stop);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            throw std::runtime_error("读取 GitHub 响应数据时网络中断");
        }
        if (read == 0) break;
        if (body.size() + read > max_bytes) {
            throw std::runtime_error("GitHub 响应内容超过安全大小上限");
        }
        body.append(buffer.data(), read);
    }
    return body;
}

} // namespace

std::string SemVer::ToString() const {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::string AppVersion() {
    return MAPLE_APP_VERSION;
}

std::string GitHubRepository() {
    return MAPLE_GITHUB_REPO;
}

std::filesystem::path ExecutablePath() {
    std::wstring buffer(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length || length >= buffer.size()) throw std::runtime_error("无法获取当前程序路径");
    buffer.resize(length);
    return std::filesystem::path(buffer);
}

std::optional<SemVer> ParseSemVer(std::string_view text) {
    if (text.starts_with('v') || text.starts_with('V')) text.remove_prefix(1);
    const auto d1 = text.find('.');
    if (d1 == std::string_view::npos) return std::nullopt;
    const auto d2 = text.find('.', d1 + 1);
    if (d2 == std::string_view::npos || text.find('.', d2 + 1) != std::string_view::npos) return std::nullopt;

    auto parse_part = [](std::string_view part, std::uint32_t& out) -> bool {
        if (part.empty() || (part.size() > 1 && part.front() == '0')) return false;
        if (!std::all_of(part.begin(), part.end(), [](unsigned char c) { return c >= '0' && c <= '9'; })) return false;
        const auto res = std::from_chars(part.data(), part.data() + part.size(), out);
        return res.ec == std::errc{} && res.ptr == part.data() + part.size();
    };

    SemVer ver{};
    if (!parse_part(text.substr(0, d1), ver.major) ||
        !parse_part(text.substr(d1 + 1, d2 - d1 - 1), ver.minor) ||
        !parse_part(text.substr(d2 + 1), ver.patch)) {
        return std::nullopt;
    }
    return ver;
}

std::optional<SemVer> ParseMapleSshTag(std::string_view tag) {
    constexpr std::string_view prefix = "maplessh-v";
    if (!tag.starts_with(prefix)) return std::nullopt;
    tag.remove_prefix(prefix.size());
    if (tag.starts_with('v') || tag.starts_with('V')) return std::nullopt;
    return ParseSemVer(tag);
}

bool IsTrustedGitHubUrl(std::string_view url) {
    try {
        const auto cracked = CrackHttpsUrl(url);
        std::string host;
        host.reserve(cracked.host.size());
        for (wchar_t wc : cracked.host) {
            if (wc <= 0x20 || wc >= 0x7F) return false;
            host.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(wc))));
        }
        return host == "github.com" ||
               host == "api.github.com" ||
               host == "objects.githubusercontent.com" ||
               host == "release-assets.githubusercontent.com" ||
               host.ends_with(".githubusercontent.com") ||
               host.ends_with(".github.com");
    } catch (...) {
        return false;
    }
}

std::string ParseSha256Checksum(std::string_view text, std::string_view expected_filename) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    const auto line_end = text.find_first_of("\r\n");
    const auto line = text.substr(0, line_end);
    if (line.size() < 64) throw std::runtime_error("SHA-256 校验文件格式无效");
    const auto hash_part = line.substr(0, 64);
    for (unsigned char c : hash_part) {
        if (!std::isxdigit(c)) throw std::runtime_error("SHA-256 校验值包含非十六进制字符");
    }
    auto rest = line.substr(64);
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t' || rest.front() == '*')) {
        rest.remove_prefix(1);
    }
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) {
        rest.remove_suffix(1);
    }
    if (!rest.empty() && !expected_filename.empty()) {
        const auto slash = rest.find_last_of("/\\");
        const auto name = slash == std::string_view::npos ? rest : rest.substr(slash + 1);
        if (LowerAscii(name) != LowerAscii(expected_filename)) {
            throw std::runtime_error("SHA-256 校验文件中的目标文件名不匹配");
        }
    }
    return LowerAscii(hash_part);
}

ReleaseInfo SelectLatestRelease(std::string_view releases_json, std::string_view current_version) {
    const auto current = ParseSemVer(current_version);
    if (!current) throw std::runtime_error("当前程序版本号格式无效");

    const auto parsed = nlohmann::json::parse(releases_json);
    if (!parsed.is_array()) throw std::runtime_error("GitHub Releases 响应格式无效");

    ReleaseInfo best;
    best.current_version = current->ToString();
    std::optional<SemVer> best_ver;

    for (const auto& item : parsed) {
        if (!item.is_object()) continue;
        if (item.value("draft", false) || item.value("prerelease", false)) continue;
        const auto tag = item.value("tag_name", std::string{});
        const auto semver = ParseMapleSshTag(tag);
        if (!semver) continue;

        std::string exe_url;
        std::uint64_t exe_size = 0;
        std::string sha_url;
        if (item.contains("assets") && item["assets"].is_array()) {
            for (const auto& asset : item["assets"]) {
                if (!asset.is_object()) continue;
                const auto name = asset.value("name", std::string{});
                const auto dl = asset.value("browser_download_url", std::string{});
                if (!IsTrustedGitHubUrl(dl)) continue;
                if (name == "MapleSSH.exe") {
                    exe_url = dl;
                    exe_size = asset.value("size", std::uint64_t{0});
                } else if (name == "MapleSSH.exe.sha256") {
                    sha_url = dl;
                }
            }
        }
        if (exe_url.empty() || sha_url.empty()) continue;

        if (!best_ver || *semver > *best_ver) {
            best_ver = *semver;
            best.found = true;
            best.latest_version = semver->ToString();
            best.tag_name = tag;
            best.title = item.value("name", std::string{});
            best.html_url = item.value("html_url", std::string{});
            best.published_at = item.value("published_at", std::string{});
            best.notes = item.value("body", std::string{});
            best.exe_url = std::move(exe_url);
            best.exe_size = exe_size;
            best.sha256_url = std::move(sha_url);
        }
    }

    if (best.found && best_ver) {
        best.update_available = (*best_ver > *current);
    }
    return best;
}

void ValidatePortablePeHeader(std::span<const std::uint8_t> header, std::uint64_t total_size) {
    if (total_size < MinExeBytes || total_size > MaxExeBytes) {
        throw std::runtime_error("下载的程序文件大小异常，已拒绝替换");
    }
    if (header.size() < 256 || header[0] != 'M' || header[1] != 'Z') {
        throw std::runtime_error("下载的文件不是有效的 Windows 可执行程序（缺少 MZ 头）");
    }
    std::uint32_t pe_offset = 0;
    std::memcpy(&pe_offset, header.data() + 0x3C, sizeof(pe_offset));
    if (pe_offset + 6 > header.size()) {
        throw std::runtime_error("下载的程序 PE 头部偏移超出范围");
    }
    if (header[pe_offset] != 'P' || header[pe_offset + 1] != 'E' ||
        header[pe_offset + 2] != 0 || header[pe_offset + 3] != 0) {
        throw std::runtime_error("下载的文件缺少有效的 PE 签名");
    }
    std::uint16_t machine = 0;
    std::memcpy(&machine, header.data() + pe_offset + 4, sizeof(machine));
    if (machine != IMAGE_FILE_MACHINE_AMD64) {
        throw std::runtime_error("下载的程序不是 Windows x64 架构可执行文件");
    }
}

ReleaseInfo CheckGitHubUpdate(std::stop_token stop, std::string_view current_version) {
    const auto api_url = "https://api.github.com/repos/" + GitHubRepository() + "/releases?per_page=30";
    const auto json_text = DownloadSmallText(api_url, L"application/vnd.github+json", 4 * 1024 * 1024, stop);
    return SelectLatestRelease(json_text, current_version);
}

std::filesystem::path DownloadVerifiedUpdate(const ReleaseInfo& release, const std::filesystem::path& target_exe,
    std::stop_token stop, const UpdateProgressCallback& on_progress) {
    if (!release.found || release.exe_url.empty() || release.sha256_url.empty()) {
        throw std::runtime_error("缺少有效的升级包下载地址");
    }
    if (on_progress) on_progress(0, release.exe_size, "正在下载 SHA-256 校验文件…");
    const auto checksum_text = DownloadSmallText(release.sha256_url, L"application/octet-stream, text/plain, */*", 64 * 1024, stop);
    const auto expected_sha256 = ParseSha256Checksum(checksum_text, "MapleSSH.exe");

    const auto parent = target_exe.parent_path();
    std::filesystem::create_directories(parent);
    const auto staged = parent / (target_exe.filename().wstring() + L".update-" + std::filesystem::path(RandomId()).wstring() + L".tmp");

    struct StagedFileGuard {
        HANDLE handle = INVALID_HANDLE_VALUE;
        std::filesystem::path path;
        bool keep = false;
        ~StagedFileGuard() {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
            if (!keep && !path.empty()) DeleteFileW(path.c_str());
        }
    } guard{INVALID_HANDLE_VALUE, staged, false};

    guard.handle = CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (guard.handle == INVALID_HANDLE_VALUE) {
        guard.path.clear();
        throw std::runtime_error("无法在程序目录创建升级临时文件，请确认当前目录具有写入权限");
    }

    HttpHandle session, connection;
    auto request = OpenGitHubGetRequest(session, connection, release.exe_url, L"application/octet-stream");

    std::uint64_t content_length = release.exe_size;
    wchar_t length_header[64]{};
    DWORD length_bytes = sizeof(length_header);
    if (WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
            length_header, &length_bytes, WINHTTP_NO_HEADER_INDEX)) {
        content_length = _wcstoui64(length_header, nullptr, 10);
    }
    if (content_length > MaxExeBytes) {
        throw std::runtime_error("升级文件体积超过安全限制");
    }

    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> md(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!md || EVP_DigestInit_ex(md.get(), EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("无法初始化 SHA-256 校验器");
    }

    std::array<std::uint8_t, 65536> buffer{};
    std::vector<std::uint8_t> pe_header;
    pe_header.reserve(4096);
    std::uint64_t downloaded = 0;

    for (;;) {
        CheckStop(stop);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            throw std::runtime_error("下载 MapleSSH.exe 过程中网络中断");
        }
        if (read == 0) break;
        if (downloaded + read > MaxExeBytes) {
            throw std::runtime_error("下载数据超过大小限制，已中止");
        }
        if (pe_header.size() < 4096) {
            const auto copy_count = std::min<std::size_t>(4096 - pe_header.size(), read);
            pe_header.insert(pe_header.end(), buffer.begin(), buffer.begin() + copy_count);
        }
        if (EVP_DigestUpdate(md.get(), buffer.data(), read) != 1) {
            throw std::runtime_error("计算 SHA-256 摘要失败");
        }
        DWORD written = 0;
        if (!WriteFile(guard.handle, buffer.data(), read, &written, nullptr) || written != read) {
            throw std::runtime_error("写入升级临时文件失败，请检查磁盘空间和目录权限");
        }
        downloaded += read;
        if (on_progress) on_progress(downloaded, content_length, "正在下载新版本安装包…");
    }

    if (content_length > 0 && downloaded != content_length) {
        throw std::runtime_error("下载文件不完整，已丢弃临时文件");
    }

    if (on_progress) on_progress(downloaded, downloaded, "正在校验 SHA-256 与可执行文件头…");
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_len = 0;
    if (EVP_DigestFinal_ex(md.get(), digest.data(), &digest_len) != 1) {
        throw std::runtime_error("完成 SHA-256 校验失败");
    }
    const auto actual_sha256 = HexDigest(std::span(digest.data(), digest_len));
    if (actual_sha256 != expected_sha256) {
        throw std::runtime_error("SHA-256 校验不一致，已拒绝安装（期望 " + expected_sha256.substr(0, 12) + "…，实际 " + actual_sha256.substr(0, 12) + "…）");
    }
    ValidatePortablePeHeader(pe_header, downloaded);

    if (!FlushFileBuffers(guard.handle) || !CloseHandle(guard.handle)) {
        guard.handle = INVALID_HANDLE_VALUE;
        throw std::runtime_error("刷新升级文件缓存失败");
    }
    guard.handle = INVALID_HANDLE_VALUE;
    guard.keep = true;
    return staged;
}

void ReplaceExecutableAtomically(const std::filesystem::path& target_exe, const std::filesystem::path& staged_exe) {
    if (!std::filesystem::exists(staged_exe)) {
        throw std::runtime_error("升级临时文件不存在，无法执行替换");
    }
    auto backup = target_exe;
    backup += L".old";
    const bool target_exists = std::filesystem::exists(target_exe);
    if (target_exists) {
        if (!MoveFileExW(target_exe.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            backup = target_exe;
            backup += L".old." + std::filesystem::path(RandomId()).wstring();
            if (!MoveFileExW(target_exe.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                throw std::runtime_error("无法重命名当前运行程序，请检查程序所在目录权限");
            }
        }
    }
    if (!MoveFileExW(staged_exe.c_str(), target_exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (target_exists) {
            MoveFileExW(backup.c_str(), target_exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        throw std::runtime_error("替换新版本程序失败，已自动回滚原程序");
    }
}

void CleanupOldExecutables(const std::filesystem::path& target_exe) noexcept {
    try {
        const auto parent = target_exe.parent_path();
        const auto base = target_exe.filename().wstring();
        const auto old_prefix = base + L".old";
        const auto tmp_prefix = base + L".update-";
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(parent, ec)) {
            if (ec || !entry.is_regular_file(ec)) continue;
            const auto name = entry.path().filename().wstring();
            if (name == old_prefix || name.starts_with(old_prefix + L".") ||
                (name.starts_with(tmp_prefix) && name.ends_with(L".tmp"))) {
                DeleteFileW(entry.path().c_str());
            }
        }
    } catch (...) {
    }
}

} // namespace maple
