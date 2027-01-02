#include "mcp_server.hpp"
#include "model.hpp"
#include "updater.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace maple {
std::vector<std::string> LocalMcpBindAddresses() {
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
    });
    std::vector<std::string> list{"127.0.0.1", "0.0.0.0", "::1"};
    auto add_unique = [&](const std::string& ip) {
        if (!ip.empty() && std::find(list.begin(), list.end(), ip) == list.end()) list.push_back(ip);
    };
    char hostname[256]{};
    if (gethostname(hostname, sizeof(hostname) - 1) == 0) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        if (getaddrinfo(hostname, nullptr, &hints, &result) == 0 && result) {
            for (auto* p = result; p != nullptr; p = p->ai_next) {
                if (p->ai_family == AF_INET) {
                    char buf[INET_ADDRSTRLEN]{};
                    const auto* addr = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
                    if (inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf))) {
                        add_unique(buf);
                    }
                }
            }
            freeaddrinfo(result);
        }
    }
    return list;
}

namespace {
using Json = nlohmann::json;
constexpr auto InvalidSocket = static_cast<std::uintptr_t>(-1);
constexpr std::size_t MaxHeaderBytes = 64 * 1024;
constexpr std::size_t MaxRequestBytes = 4 * 1024 * 1024;
constexpr std::size_t MaxConcurrentClients = 32;
constexpr int MaxKeepAliveRequests = 200;
constexpr int KeepAliveIdleSeconds = 60;
constexpr std::uintmax_t MaxLogFileBytes = 2 * 1024 * 1024;

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string Trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

bool AllowedOrigin(const std::string& origin, const std::string& bound_host) {
    if (origin.empty()) return true;
    std::vector<std::string> allowed{"http://localhost", "http://127.0.0.1", "http://[::1]"};
    if (!bound_host.empty() && bound_host != "0.0.0.0" && bound_host != "::") {
        std::string host = bound_host;
        if (host.find(':') != std::string::npos && !host.starts_with("[")) host = "[" + host + "]";
        allowed.push_back("http://" + host);
    }
    for (const auto& prefix : allowed) {
        if (origin == prefix) return true;
        if (origin.starts_with(prefix + ":")) {
            const auto port = origin.substr(prefix.size() + 1);
            if (!port.empty() && std::all_of(port.begin(), port.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return true;
        }
    }
    return false;
}

std::string HttpResponse(int status, std::string_view reason, std::string_view body,
    bool keep_alive = false, std::string_view content_type = "application/json", std::string_view extra_headers = {}) {
    std::ostringstream response;
    response << "HTTP/1.1 " << status << ' ' << reason << "\r\n";
    if (!content_type.empty() && (!body.empty() || status == 200)) {
        response << "Content-Type: " << content_type << "\r\n";
    }
    response << "Content-Length: " << body.size() << "\r\n"
             << "Cache-Control: no-store\r\n";
    if (!extra_headers.empty()) response << extra_headers;
    if (keep_alive) {
        response << "Connection: keep-alive\r\nKeep-Alive: timeout=" << KeepAliveIdleSeconds << ", max=" << MaxKeepAliveRequests << "\r\n";
    } else {
        response << "Connection: close\r\n";
    }
    response << "\r\n" << body;
    return response.str();
}

Json ErrorResponse(const Json& id, int code, std::string_view message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}
Json TextResult(std::string text, bool error = false) {
    return {{"content", Json::array({{{"type", "text"}, {"text", std::move(text)}}})}, {"isError", error}};
}
Json Tool(std::string name, std::string description, Json schema) {
    return {{"name", std::move(name)}, {"description", std::move(description)}, {"inputSchema", std::move(schema)}};
}

// Returns >0 bytes read, 0 on clean EOF, -1 on error/stop, -2 on timeout.
int ReceiveChunk(SOCKET client, char* buffer, int capacity, const std::atomic<bool>& stopping, std::chrono::steady_clock::time_point deadline) {
    for (;;) {
        if (stopping) return -1;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return -2;
        const auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const auto wait_ms = std::min<long long>(100, std::max<long long>(1, remaining_ms));
        fd_set ready; FD_ZERO(&ready); FD_SET(client, &ready);
        timeval timeout{static_cast<long>(wait_ms / 1000), static_cast<long>((wait_ms % 1000) * 1000)};
        const auto selected = select(0, &ready, nullptr, nullptr, &timeout);
        if (selected == SOCKET_ERROR) return -1;
        if (selected == 0) continue;
        const auto count = recv(client, buffer, capacity, 0);
        if (count == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) continue;
            return -1;
        }
        return count;
    }
}

void SendAll(SOCKET client, std::string_view response, const std::atomic<bool>& stopping) {
    std::size_t offset = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (offset < response.size()) {
        if (stopping || std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("MCP 服务关闭或响应发送超时");
        fd_set ready; FD_ZERO(&ready); FD_SET(client, &ready);
        timeval timeout{0, 100000};
        const auto selected = select(0, nullptr, &ready, nullptr, &timeout);
        if (selected == SOCKET_ERROR) throw std::runtime_error("MCP 客户端连接失效");
        if (selected == 0) continue;
        const auto count = send(client, response.data() + offset, static_cast<int>(response.size() - offset), 0);
        if (count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) continue;
        if (count <= 0) throw std::runtime_error("MCP 响应发送失败");
        offset += static_cast<std::size_t>(count);
    }
}

std::string FormatPeer(const sockaddr_storage& storage) {
    char ip[INET6_ADDRSTRLEN]{};
    std::uint16_t port = 0;
    if (storage.ss_family == AF_INET) {
        const auto* addr = reinterpret_cast<const sockaddr_in*>(&storage);
        inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip));
        port = ntohs(addr->sin_port);
        return std::string(ip) + ":" + std::to_string(port);
    }
    if (storage.ss_family == AF_INET6) {
        const auto* addr = reinterpret_cast<const sockaddr_in6*>(&storage);
        inet_ntop(AF_INET6, &addr->sin6_addr, ip, sizeof(ip));
        port = ntohs(addr->sin6_port);
        return "[" + std::string(ip) + "]:" + std::to_string(port);
    }
    return "unknown";
}

std::string CurrentLocalTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        static_cast<unsigned int>(st.wYear), static_cast<unsigned int>(st.wMonth), static_cast<unsigned int>(st.wDay),
        static_cast<unsigned int>(st.wHour), static_cast<unsigned int>(st.wMinute), static_cast<unsigned int>(st.wSecond),
        static_cast<unsigned int>(st.wMilliseconds));
    return buf;
}

bool FileTool(std::string_view name) {
    return name == "list_directory" || name == "upload_file" || name == "download_file" || name == "get_file_job" || name == "cancel_file_job";
}
void ValidateFileArguments(std::string_view name, const Json& arguments) {
    if (!arguments.is_object()) throw std::runtime_error("文件工具参数必须是对象");
    std::set<std::string> fields;
    if (name == "get_file_job" || name == "cancel_file_job") fields = {"job_id"};
    else if (name == "list_directory") fields = {"session_id", "path"};
    else fields = {"session_id", "local_path", "remote_path", "overwrite"};
    for (const auto& [field, value] : arguments.items()) {
        if (!fields.contains(field)) throw std::runtime_error("不支持的文件工具参数");
        if (field == "overwrite") { if (!value.is_boolean()) throw std::runtime_error("overwrite 必须是布尔值"); }
        else if (!value.is_string() || value.get_ref<const std::string&>().empty() || value.get_ref<const std::string&>().size() > 32768 || value.get_ref<const std::string&>().find('\0') != std::string::npos)
            throw std::runtime_error("文件工具字符串参数无效");
    }
    for (const auto& field : fields) if (field != "path" && field != "overwrite" && !arguments.contains(field)) throw std::runtime_error("文件工具缺少必需参数: " + field);
}
std::string RequireString(const Json& object, std::string_view name) {
    if (!object.is_object() || !object.contains(name) || !object.at(name).is_string()) throw std::runtime_error("参数必须包含字符串字段: " + std::string(name));
    return object.at(name).get<std::string>();
}

std::string NegotiateProtocolVersion(const Json& request) {
    static constexpr std::array<std::string_view, 4> supported{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
    if (request.contains("params") && request.at("params").is_object() &&
        request.at("params").contains("protocolVersion") && request.at("params").at("protocolVersion").is_string()) {
        const auto requested = request.at("params").at("protocolVersion").get<std::string>();
        for (const auto candidate : supported) {
            if (requested == candidate) return requested;
        }
    }
    return "2025-11-25";
}

// Decode one HTTP/1.1 chunked body from rx_buffer, reading more bytes from socket as needed.
std::string ReadChunkedBody(SOCKET client, std::string& rx_buffer, const std::atomic<bool>& stopping) {
    std::string body;
    std::array<char, 8192> scratch{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    auto ensure_bytes = [&](std::size_t min_bytes) {
        while (rx_buffer.size() < min_bytes) {
            const int got = ReceiveChunk(client, scratch.data(), static_cast<int>(scratch.size()), stopping, deadline);
            if (got <= 0) throw std::runtime_error("MCP 分块请求体读取失败或超时");
            rx_buffer.append(scratch.data(), static_cast<std::size_t>(got));
        }
    };
    auto read_line = [&]() {
        for (;;) {
            const auto pos = rx_buffer.find("\r\n");
            if (pos != std::string::npos) {
                std::string line = rx_buffer.substr(0, pos);
                rx_buffer.erase(0, pos + 2);
                return line;
            }
            if (rx_buffer.size() > MaxHeaderBytes) throw std::runtime_error("MCP 分块头过长");
            const int got = ReceiveChunk(client, scratch.data(), static_cast<int>(scratch.size()), stopping, deadline);
            if (got <= 0) throw std::runtime_error("MCP 分块头读取失败或超时");
            rx_buffer.append(scratch.data(), static_cast<std::size_t>(got));
        }
    };
    for (;;) {
        auto size_line = read_line();
        const auto semi = size_line.find(';');
        if (semi != std::string::npos) size_line.resize(semi);
        size_line = Trim(size_line);
        if (size_line.empty()) throw std::runtime_error("MCP 分块长度为空");
        std::size_t chunk_size = 0;
        const auto parsed = std::from_chars(size_line.data(), size_line.data() + size_line.size(), chunk_size, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != size_line.data() + size_line.size()) {
            throw std::runtime_error("MCP 分块长度无效");
        }
        if (chunk_size == 0) {
            // Drain optional trailer headers until empty line
            while (!read_line().empty()) {}
            return body;
        }
        if (body.size() + chunk_size > MaxRequestBytes) throw std::runtime_error("MCP 请求体过大");
        ensure_bytes(chunk_size + 2);
        if (rx_buffer[chunk_size] != '\r' || rx_buffer[chunk_size + 1] != '\n') {
            throw std::runtime_error("MCP 分块结束符无效");
        }
        body.append(rx_buffer.data(), chunk_size);
        rx_buffer.erase(0, chunk_size + 2);
    }
}
} // namespace

McpServer::McpServer(Callbacks callbacks) : callbacks_(std::move(callbacks)) {
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("无法初始化 MCP 网络服务");
    });
}

McpServer::~McpServer() { Stop(); }

void McpServer::SetLogPath(std::filesystem::path log_path) {
    const std::lock_guard lock(log_mutex_);
    log_path_ = std::move(log_path);
}

void McpServer::LogLine(std::string_view message) {
    const std::lock_guard lock(log_mutex_);
    if (log_path_.empty()) return;
    try {
        std::error_code ec;
        if (!log_path_.parent_path().empty()) {
            std::filesystem::create_directories(log_path_.parent_path(), ec);
        }
        const auto size = std::filesystem::exists(log_path_, ec) ? std::filesystem::file_size(log_path_, ec) : 0;
        if (!ec && size >= MaxLogFileBytes) {
            auto backup = log_path_;
            backup += L".old";
            std::filesystem::remove(backup, ec);
            std::filesystem::rename(log_path_, backup, ec);
        }
        std::ofstream stream(log_path_, std::ios::binary | std::ios::app);
        if (stream) {
            stream << '[' << CurrentLocalTimestamp() << "] " << message << "\r\n";
        }
    } catch (...) {}
}

void McpServer::Start(std::uint16_t port) {
    Start(DefaultMcpHost, port);
}

void McpServer::Start(std::string host, std::uint16_t port) {
    if (running_) return;
    const auto normalized_host = NormalizeMcpHost(host);
    in_addr addr4{};
    in6_addr addr6{};
    const bool is_ipv4 = inet_pton(AF_INET, normalized_host.c_str(), &addr4) == 1;
    const bool is_ipv6 = !is_ipv4 && inet_pton(AF_INET6, normalized_host.c_str(), &addr6) == 1;
    if (!is_ipv4 && !is_ipv6) throw std::runtime_error("MCP 监听 IP 无效：" + normalized_host);

    const SOCKET listener = socket(is_ipv4 ? AF_INET : AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) throw std::runtime_error("无法创建 MCP 监听套接字");
    const BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    int bind_result = SOCKET_ERROR;
    if (is_ipv4) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr = addr4;
        bind_result = bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    } else {
        sockaddr_in6 address{};
        address.sin6_family = AF_INET6;
        address.sin6_port = htons(port);
        address.sin6_addr = addr6;
        bind_result = bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    }
    if (bind_result == SOCKET_ERROR || listen(listener, SOMAXCONN) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        closesocket(listener);
        LogLine("START_FAILED host=" + normalized_host + " port=" + std::to_string(port) + " wsa=" + std::to_string(err));
        if (err == WSAEADDRINUSE) {
            throw std::runtime_error("MCP 端口 " + std::to_string(port) + " 已被占用，请更换端口");
        }
        if (err == WSAEADDRNOTAVAIL) {
            throw std::runtime_error("无法绑定到本机 IP " + normalized_host + "，请检查该地址是否属于本机网卡");
        }
        if (err == WSAEACCES) {
            throw std::runtime_error("无权限绑定到 " + FormatMcpEndpoint(normalized_host, port) + "（端口受系统保留或被安全策略阻止）");
        }
        throw std::runtime_error("无法启动 MCP 服务（错误码 " + std::to_string(err) + "）");
    }

    std::uint16_t actual_port = port;
    if (is_ipv4) {
        sockaddr_in actual{}; int actual_size = sizeof(actual);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&actual), &actual_size) == 0) actual_port = ntohs(actual.sin_port);
    } else {
        sockaddr_in6 actual{}; int actual_size = sizeof(actual);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&actual), &actual_size) == 0) actual_port = ntohs(actual.sin6_port);
    }
    listen_socket_ = static_cast<std::uintptr_t>(listener);
    host_ = normalized_host;
    port_ = actual_port;
    running_ = true;
    stopping_ = false;
    LogLine("START " + EndpointUrl());
    worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
}

std::string McpServer::EndpointUrl() const {
    return FormatMcpEndpoint(host_.empty() ? std::string(DefaultMcpHost) : host_, port_);
}

void McpServer::ReapFinishedWorkers() {
    std::vector<std::thread> to_join;
    {
        const std::lock_guard lock(client_mutex_);
        auto it = client_workers_.begin();
        while (it != client_workers_.end()) {
            if (it->finished->load(std::memory_order_acquire)) {
                to_join.push_back(std::move(it->thread));
                it = client_workers_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& t : to_join) {
        if (t.joinable()) t.join();
    }
}

void McpServer::Stop() {
    const bool was_running = running_.exchange(false);
    stopping_ = true;
    {
        const std::lock_guard lock(client_mutex_);
        for (const auto sock : active_clients_) {
            shutdown(static_cast<SOCKET>(sock), SD_BOTH);
        }
    }
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    const auto listener = listen_socket_.exchange(InvalidSocket);
    if (listener != InvalidSocket) {
        closesocket(static_cast<SOCKET>(listener));
    }
    std::vector<ClientWorker> remaining;
    {
        const std::lock_guard lock(client_mutex_);
        remaining.swap(client_workers_);
    }
    for (auto& w : remaining) {
        if (w.thread.joinable()) w.thread.join();
    }
    port_ = 0;
    if (was_running) LogLine("STOP");
}

void McpServer::Run(std::stop_token stop) {
    while (!stop.stop_requested() && !stopping_) {
        ReapFinishedWorkers();
        const auto listener = listen_socket_.load();
        if (listener == InvalidSocket) break;
        fd_set readable; FD_ZERO(&readable); FD_SET(static_cast<SOCKET>(listener), &readable);
        timeval timeout{0, 200000};
        const int ready = select(0, &readable, nullptr, nullptr, &timeout);
        if (ready <= 0) continue;
        sockaddr_storage peer_addr{};
        int peer_len = sizeof(peer_addr);
        const SOCKET client = accept(static_cast<SOCKET>(listener), reinterpret_cast<sockaddr*>(&peer_addr), &peer_len);
        if (client == INVALID_SOCKET) continue;

        const auto peer = FormatPeer(peer_addr);
        const auto raw_client = static_cast<std::uintptr_t>(client);
        auto finished = std::make_shared<std::atomic<bool>>(false);
        bool accepted = false;
        {
            const std::lock_guard lock(client_mutex_);
            if (!stopping_ && active_clients_.size() < MaxConcurrentClients) {
                active_clients_.insert(raw_client);
                client_workers_.push_back(ClientWorker{
                    std::thread([this, raw_client, peer, finished] {
                        HandleClient(raw_client, peer);
                        finished->store(true, std::memory_order_release);
                    }),
                    finished
                });
                accepted = true;
            }
        }
        if (!accepted) {
            LogLine("REJECT " + peer + " reason=too-many-connections");
            const auto busy = HttpResponse(503, "Service Unavailable", "{\"error\":\"MCP server busy\"}", false);
            send(client, busy.data(), static_cast<int>(busy.size()), 0);
            shutdown(client, SD_SEND);
            closesocket(client);
        }
    }
}

void McpServer::HandleClient(std::uintptr_t raw_client, std::string peer) {
    const SOCKET client = static_cast<SOCKET>(raw_client);
    struct SocketGuard {
        McpServer* self;
        SOCKET sock;
        std::uintptr_t raw;
        ~SocketGuard() {
            shutdown(sock, SD_SEND);
            {
                const std::lock_guard lock(self->client_mutex_);
                self->active_clients_.erase(raw);
            }
            closesocket(sock);
        }
    } guard{this, client, raw_client};

    u_long nonblocking = 1;
    if (ioctlsocket(client, FIONBIO, &nonblocking) != 0) return;
    const BOOL nodelay = TRUE;
    setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    std::string rx_buffer;
    std::array<char, 8192> scratch{};
    int served_requests = 0;
    std::string close_reason = "done";

    while (!stopping_ && served_requests < MaxKeepAliveRequests) {
        std::size_t header_end = rx_buffer.find("\r\n\r\n");
        if (header_end == std::string::npos) {
            const auto idle_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(KeepAliveIdleSeconds);
            bool header_ready = false;
            bool failed = false;
            while (!stopping_) {
                const auto deadline = rx_buffer.empty() ? idle_deadline
                    : std::min(idle_deadline, std::chrono::steady_clock::now() + std::chrono::seconds(15));
                const int got = ReceiveChunk(client, scratch.data(), static_cast<int>(scratch.size()), stopping_, deadline);
                if (got == 0) {
                    close_reason = rx_buffer.empty() ? "eof" : "truncated-header";
                    failed = true;
                    break;
                }
                if (got == -2) {
                    close_reason = rx_buffer.empty() ? "idle-timeout" : "header-timeout";
                    failed = true;
                    break;
                }
                if (got < 0) {
                    close_reason = stopping_ ? "server-stop" : "recv-error";
                    failed = true;
                    break;
                }
                rx_buffer.append(scratch.data(), static_cast<std::size_t>(got));
                header_end = rx_buffer.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    header_ready = true;
                    break;
                }
                if (rx_buffer.size() > MaxHeaderBytes) {
                    const auto resp = HttpResponse(431, "Request Header Fields Too Large",
                        ErrorResponse(nullptr, -32600, "MCP 请求头过大").dump(), false);
                    try { SendAll(client, resp, stopping_); } catch (...) {}
                    close_reason = "header-too-large";
                    failed = true;
                    break;
                }
            }
            if (failed || !header_ready) break;
        }

        const auto req_start = std::chrono::steady_clock::now();
        bool keep_alive = false;
        std::string method;
        std::string path;
        try {
            const std::string header_block = rx_buffer.substr(0, header_end);
            rx_buffer.erase(0, header_end + 4);

            std::istringstream lines(header_block);
            std::string line;
            if (!std::getline(lines, line)) throw std::runtime_error("MCP 请求行无效");
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream request_line(line);
            std::string raw_path, version;
            request_line >> method >> raw_path >> version;
            const auto qpos = raw_path.find('?');
            path = (qpos == std::string::npos) ? raw_path : raw_path.substr(0, qpos);
            if (path == "/mcp/") path = "/mcp";

            std::map<std::string, std::string> headers;
            while (std::getline(lines, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto separator = line.find(':');
                if (separator == std::string::npos) continue;
                headers[Lower(Trim(line.substr(0, separator)))] = Trim(line.substr(separator + 1));
            }

            const auto conn_hdr = Lower(headers["connection"]);
            const bool is_http10 = (version == "HTTP/1.0");
            keep_alive = is_http10
                ? (conn_hdr.find("keep-alive") != std::string::npos)
                : (conn_hdr.find("close") == std::string::npos);
            if (served_requests + 1 >= MaxKeepAliveRequests) keep_alive = false;

            const auto te_hdr = Lower(headers["transfer-encoding"]);
            const bool is_chunked = te_hdr.find("chunked") != std::string::npos;
            std::string body;
            if (is_chunked) {
                body = ReadChunkedBody(client, rx_buffer, stopping_);
            } else if (headers.contains("content-length")) {
                std::size_t content_length = 0;
                const auto& value = headers["content-length"];
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), content_length);
                if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || content_length > MaxRequestBytes) {
                    keep_alive = false;
                    throw std::runtime_error("MCP 请求体大小无效或超过 4 MiB");
                }
                const auto body_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                while (rx_buffer.size() < content_length) {
                    const int got = ReceiveChunk(client, scratch.data(), static_cast<int>(scratch.size()), stopping_, body_deadline);
                    if (got <= 0) {
                        keep_alive = false;
                        throw std::runtime_error("MCP 请求体读取失败或超时");
                    }
                    rx_buffer.append(scratch.data(), static_cast<std::size_t>(got));
                }
                body = rx_buffer.substr(0, content_length);
                rx_buffer.erase(0, content_length);
            }

            ++served_requests;
            auto log_req = [&](int status, std::string_view detail) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - req_start).count();
                std::string msg = peer + " " + method + " " + path + " -> " + std::to_string(status);
                if (!detail.empty()) { msg += " "; msg += detail; }
                msg += " " + std::to_string(ms) + "ms";
                msg += keep_alive ? " keep-alive" : " close";
                LogLine(msg);
            };

            if (!AllowedOrigin(headers["origin"], host_)) {
                const auto response = HttpResponse(403, "Forbidden", "{\"error\":\"invalid Origin\"}", false);
                keep_alive = false;
                SendAll(client, response, stopping_);
                log_req(403, "invalid-origin");
                close_reason = "forbidden-origin";
                break;
            }
            if (path != "/mcp") {
                const auto response = HttpResponse(404, "Not Found", "{\"error\":\"MCP endpoint is /mcp\"}", keep_alive);
                SendAll(client, response, stopping_);
                log_req(404, "wrong-path");
                if (!keep_alive) { close_reason = "client-close"; break; }
                continue;
            }
            if (method == "OPTIONS") {
                const auto response = HttpResponse(204, "No Content", "", keep_alive, "", "Allow: POST, DELETE, OPTIONS\r\n");
                SendAll(client, response, stopping_);
                log_req(204, "options");
                if (!keep_alive) { close_reason = "client-close"; break; }
                continue;
            }
            if (method == "DELETE") {
                const auto response = HttpResponse(204, "No Content", "", keep_alive, "");
                SendAll(client, response, stopping_);
                log_req(204, "session-delete");
                if (!keep_alive) { close_reason = "client-close"; break; }
                continue;
            }
            if (method != "POST") {
                const int code = (method == "GET") ? 405 : 404;
                const char* reason = (method == "GET") ? "Method Not Allowed" : "Not Found";
                const auto response = HttpResponse(code, reason, "{\"error\":\"MCP endpoint requires POST /mcp\"}",
                    keep_alive, "application/json", method == "GET" ? "Allow: POST, DELETE, OPTIONS\r\n" : "");
                SendAll(client, response, stopping_);
                log_req(code, "unsupported-method");
                if (!keep_alive) { close_reason = "client-close"; break; }
                continue;
            }

            std::string rpc_method;
            std::string tool_name;
            const auto response_body = HandleMessage(body, rpc_method, tool_name);
            const int status = response_body.empty() ? 202 : 200;
            const auto response = response_body.empty()
                ? HttpResponse(202, "Accepted", "", keep_alive, "text/plain")
                : HttpResponse(200, "OK", response_body, keep_alive, "application/json");
            SendAll(client, response, stopping_);
            std::string detail = "rpc=" + rpc_method;
            if (!tool_name.empty()) detail += " tool=" + tool_name;
            if (is_chunked) detail += " chunked";
            log_req(status, detail);
            if (!keep_alive) { close_reason = "client-close"; break; }
        } catch (const std::exception& error) {
            keep_alive = false;
            LogLine(peer + " " + (method.empty() ? "?" : method) + " " + (path.empty() ? "?" : path) + " -> 400 error=" + error.what());
            const auto response = HttpResponse(400, "Bad Request", ErrorResponse(nullptr, -32600, error.what()).dump(), false);
            try { SendAll(client, response, stopping_); } catch (...) {}
            close_reason = "bad-request";
            break;
        }
    }

    if (served_requests > 0 || (close_reason != "eof" && close_reason != "idle-timeout" && close_reason != "server-stop")) {
        LogLine("CLOSE " + peer + " reqs=" + std::to_string(served_requests) + " reason=" + close_reason);
    }
}

std::string McpServer::HandleMessage(std::string_view body, std::string& rpc_method, std::string& tool_name) {
    const auto request = Json::parse(body);
    if (!request.is_object() || request.value("jsonrpc", "") != "2.0" || !request.contains("method") || !request.at("method").is_string()) {
        throw std::runtime_error("无效的 JSON-RPC 请求");
    }
    const auto id = request.contains("id") ? request.at("id") : Json(nullptr);
    rpc_method = request.at("method").get<std::string>();
    if (!request.contains("id")) return {};
    if (rpc_method == "initialize") {
        const auto version = NegotiateProtocolVersion(request);
        return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {
            {"protocolVersion", version},
            {"capabilities", {{"tools", {{"listChanged", false}}}}},
            {"serverInfo", {{"name", "MapleSSH"}, {"version", AppVersion()}}},
            {"instructions", "仅允许访问用户已在 MapleSSH 中打开的 SSH 或串口会话；密码、私钥和主机指纹不会通过 MCP 返回。"}
        }}}.dump();
    }
    if (rpc_method == "ping") return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", Json::object()}}.dump();
    if (rpc_method == "tools/list") {
        const auto empty = Json{{"type", "object"}, {"additionalProperties", false}};
        const auto session_id = Json{{"type", "object"}, {"properties", Json{{"session_id", Json{{"type", "string"}}}}}, {"required", Json::array({"session_id"})}, {"additionalProperties", false}};
        const auto send_input = Json{{"type", "object"}, {"properties", Json{{"session_id", Json{{"type", "string"}}}, {"text", Json{{"type", "string"}}}}}, {"required", Json::array({"session_id", "text"})}, {"additionalProperties", false}};
        const auto read_output = Json{{"type", "object"}, {"properties", Json{{"session_id", Json{{"type", "string"}}}, {"max_bytes", Json{{"type", "integer"}, {"minimum", 1}, {"maximum", 1048576}}}}}, {"required", Json::array({"session_id"})}, {"additionalProperties", false}};
        auto tools = Json::array({
            Tool("list_sessions", "列出 MapleSSH 中已配置的 SSH/串口会话，不包含密码、私钥和主机指纹。", empty),
            Tool("get_session_status", "读取一个已配置会话的打开和连接状态。", session_id),
            Tool("send_terminal_input", "向一个已打开且已连接的终端发送输入，不会自动创建连接。", send_input),
            Tool("read_terminal_output", "读取一个已打开终端最近的输出。", read_output),
            Tool("disconnect_session", "断开一个已打开的终端。", session_id),
            Tool("connect_session", "使用 MapleSSH 已保存的凭据开始连接指定会话；可能需要在界面确认主机指纹。", session_id)
        });
        const auto string = Json{{"type", "string"}, {"minLength", 1}, {"maxLength", 32768}};
        auto directory = session_id;
        directory["properties"]["path"] = string;
        auto transfer = session_id;
        transfer["properties"]["local_path"] = string; transfer["properties"]["remote_path"] = string;
        transfer["properties"]["overwrite"] = Json{{"type", "boolean"}, {"default", false}};
        transfer["required"] = Json::array({"session_id", "local_path", "remote_path"});
        const auto job = Json{{"type", "object"}, {"properties", {{"job_id", string}}}, {"required", Json::array({"job_id"})}, {"additionalProperties", false}};
        tools.push_back(Tool("list_directory", "异步列出远程目录，返回 job_id；使用 get_file_job 获取结果。", directory));
        tools.push_back(Tool("upload_file", "异步上传本机普通文件。需用户在 MapleSSH 界面批准本机绝对路径；默认不覆盖，返回 job_id。", transfer));
        tools.push_back(Tool("download_file", "异步下载远程普通文件。需用户在 MapleSSH 界面批准本机绝对路径；默认不覆盖，返回 job_id。", transfer));
        tools.push_back(Tool("get_file_job", "查询文件任务：awaiting_approval、running、succeeded、failed 或 cancelled，含进度及目录结果。", job));
        tools.push_back(Tool("cancel_file_job", "取消等待批准或进行中的文件任务，不重试操作。", job));
        return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"tools", tools}}}}.dump();
    }
    if (rpc_method != "tools/call") return ErrorResponse(id, -32601, "未知的 MCP 方法").dump();
    const auto& params = request.at("params");
    tool_name = RequireString(params, "name");
    const auto arguments = params.contains("arguments") ? params.at("arguments") : Json::object();
    try {
        std::string output;
        if (tool_name == "list_sessions") output = callbacks_.list_sessions();
        else if (tool_name == "get_session_status") output = callbacks_.session_status(RequireString(arguments, "session_id"));
        else if (tool_name == "send_terminal_input") output = callbacks_.send_input(RequireString(arguments, "session_id"), RequireString(arguments, "text"));
        else if (tool_name == "read_terminal_output") {
            std::size_t max_bytes = 64 * 1024;
            if (arguments.contains("max_bytes")) {
                if (!arguments.at("max_bytes").is_number_integer()) throw std::runtime_error("max_bytes 必须是整数");
                max_bytes = std::clamp<std::size_t>(arguments.at("max_bytes").get<std::size_t>(), 1, 1024 * 1024);
            }
            output = callbacks_.read_output(RequireString(arguments, "session_id"), max_bytes);
        } else if (tool_name == "disconnect_session") output = callbacks_.disconnect(RequireString(arguments, "session_id"));
        else if (tool_name == "connect_session") output = callbacks_.connect(RequireString(arguments, "session_id"));
        else if (FileTool(tool_name)) {
            ValidateFileArguments(tool_name, arguments);
            if (!callbacks_.files) throw std::runtime_error("文件工具尚未接入");
            output = callbacks_.files(tool_name, arguments.dump());
        }
        else return ErrorResponse(id, -32602, "未知的工具: " + tool_name).dump();
        auto result = TextResult(output); try { result["structuredContent"] = Json::parse(output); } catch (...) { }
        return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}}.dump();
    } catch (const std::exception& error) {
        return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", TextResult(error.what(), true)}}.dump();
    }
}
} // namespace maple
