#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace maple {
std::vector<std::string> LocalMcpBindAddresses();
class McpServer final {
public:
    struct Callbacks {
        std::function<std::string()> list_sessions;
        std::function<std::string(std::string_view)> session_status;
        std::function<std::string(std::string_view, std::string_view)> send_input;
        std::function<std::string(std::string_view, std::size_t)> read_output;
        std::function<std::string(std::string_view)> disconnect;
        std::function<std::string(std::string_view)> connect;
        std::function<std::string(std::string_view, std::string_view)> files;
    };
    explicit McpServer(Callbacks callbacks);
    ~McpServer();
    void SetLogPath(std::filesystem::path log_path);
    void Start(std::uint16_t port = 18542);
    void Start(std::string host, std::uint16_t port = 18542);
    void Stop();
    bool Running() const { return running_; }
    std::string Host() const { return host_; }
    std::uint16_t Port() const { return port_; }
    std::string EndpointUrl() const;
private:
    struct ClientWorker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> finished;
    };
    void Run(std::stop_token stop);
    void ReapFinishedWorkers();
    void HandleClient(std::uintptr_t client, std::string peer);
    std::string HandleMessage(std::string_view body, std::string& rpc_method, std::string& tool_name);
    void LogLine(std::string_view message);
    Callbacks callbacks_;
    std::jthread worker_;
    std::atomic<std::uintptr_t> listen_socket_{static_cast<std::uintptr_t>(-1)};
    std::string host_ = "127.0.0.1";
    std::uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{true};
    std::mutex client_mutex_;
    std::set<std::uintptr_t> active_clients_;
    std::vector<ClientWorker> client_workers_;
    std::mutex log_mutex_;
    std::filesystem::path log_path_;
};
}

