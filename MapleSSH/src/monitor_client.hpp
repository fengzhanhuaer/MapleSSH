#pragma once
#include "model.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace maple {

struct MountInfo {
    std::string filesystem;
    std::string mount_point;
    std::uint64_t total_bytes = 0;
    std::uint64_t used_bytes = 0;
    std::uint64_t avail_bytes = 0;
    double used_percent = 0.0;
};

struct ProcessInfo {
    int pid = 0;
    double cpu_percent = 0.0;
    std::uint64_t rss_bytes = 0;
    std::string command;
};

enum class DockerState { Unknown, Available, NotInstalled, PermissionOrDaemonError };

struct DockerContainerInfo {
    std::string id;
    std::string name;
    std::string image;
    std::string state;
    std::string status;
    std::string cpu_percent;
    std::string mem_usage;
    std::string mem_percent;
    std::string net_io;
    std::string ports;
};

struct MonitorSnapshot {
    bool connected = false;
    bool has_data = false;
    std::string error;

    std::string hostname;
    std::string os_kernel;
    std::uint64_t uptime_seconds = 0;
    double load_1 = 0.0;
    double load_5 = 0.0;
    double load_15 = 0.0;

    std::uint32_t cpu_cores = 0;
    double cpu_percent = 0.0;

    std::uint64_t mem_total_bytes = 0;
    std::uint64_t mem_used_bytes = 0;
    std::uint64_t mem_cached_bytes = 0;
    double mem_percent = 0.0;

    std::uint64_t swap_total_bytes = 0;
    std::uint64_t swap_used_bytes = 0;
    double swap_percent = 0.0;

    std::string primary_interface;
    double net_rx_bytes_per_sec = 0.0;
    double net_tx_bytes_per_sec = 0.0;
    std::uint64_t net_rx_total = 0;
    std::uint64_t net_tx_total = 0;

    std::deque<double> cpu_history;
    std::deque<double> mem_history;
    std::deque<double> rx_history;
    std::deque<double> tx_history;

    std::vector<MountInfo> mounts;
    std::vector<ProcessInfo> processes;

    DockerState docker_state = DockerState::Unknown;
    std::vector<DockerContainerInfo> containers;
    std::uint64_t sample_seq = 0;
};

struct MonitorAccumulator {
    bool has_prev_cpu = false;
    std::uint64_t prev_cpu_total = 0;
    std::uint64_t prev_cpu_idle = 0;

    bool has_prev_net = false;
    std::uint64_t prev_net_rx = 0;
    std::uint64_t prev_net_tx = 0;

    MonitorSnapshot snapshot;
};

std::string BuildMonitorProbeScript(bool include_docker);
void ParseMonitorOutput(std::string_view raw_output, double elapsed_seconds, bool included_docker, MonitorAccumulator& acc);

std::string FormatHumanBytes(std::uint64_t bytes);
std::string FormatByteRate(double bytes_per_sec);
std::string FormatUptime(std::uint64_t seconds);
std::string FormatUnixPermissions(std::uint32_t mode, bool is_dir, bool is_link);

class MonitorClient final {
public:
    MonitorClient(Session session, Credential credential, std::string pinned_key);
    ~MonitorClient();

    MonitorSnapshot Snapshot() const;
    void SetPaused(bool paused);
    bool IsPaused() const;
    void SetIntervalMs(int interval_ms);
    void SetIncludeDocker(bool include_docker);
    void RequestRefresh(bool force_docker = false);
    void Stop();

private:
    void Run(std::stop_token stop);

    Session session_;
    Credential credential_;
    std::string pinned_key_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    MonitorAccumulator accumulator_;
    bool paused_ = false;
    bool include_docker_ = false;
    bool force_docker_once_ = true;
    bool refresh_requested_ = true;
    int interval_ms_ = 3000;
    std::jthread worker_;
};

} // namespace maple
