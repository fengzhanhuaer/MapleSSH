#include "monitor_client.hpp"
#include "ssh_transport.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>

namespace maple {
namespace {

constexpr std::size_t MaxHistoryPoints = 60;

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> SplitLines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto next = text.find('\n', pos);
        auto line = next == std::string_view::npos ? text.substr(pos) : text.substr(pos, next - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return lines;
}

std::vector<std::string_view> SplitTabs(std::string_view line) {
    std::vector<std::string_view> cols;
    std::size_t pos = 0;
    for (;;) {
        const auto next = line.find('\t', pos);
        if (next == std::string_view::npos) {
            cols.push_back(line.substr(pos));
            break;
        }
        cols.push_back(line.substr(pos, next - pos));
        pos = next + 1;
    }
    return cols;
}

void PushHistory(std::deque<double>& history, double value) {
    history.push_back(value);
    while (history.size() > MaxHistoryPoints) history.pop_front();
}

bool IsIgnoredNetInterface(std::string_view iface) {
    return iface == "lo" ||
           iface.starts_with("veth") ||
           iface.starts_with("br-") ||
           iface.starts_with("docker") ||
           iface.starts_with("cni") ||
           iface.starts_with("flannel") ||
           iface.starts_with("cali") ||
           iface.starts_with("virbr");
}

bool IsPseudoFilesystem(std::string_view fs, std::string_view mount) {
    if (mount == "/") return false;
    if (fs == "tmpfs" || fs == "devtmpfs" || fs == "squashfs" || fs == "overlay" ||
        fs == "aufs" || fs == "udev" || fs == "efivarfs" || fs == "nsfs" || fs == "shm") {
        return true;
    }
    if (mount.starts_with("/proc") || mount.starts_with("/sys") || mount.starts_with("/dev") ||
        mount.starts_with("/run") || mount.starts_with("/snap/") ||
        mount.starts_with("/var/lib/docker/overlay2") || mount.starts_with("/var/lib/containers/")) {
        return true;
    }
    return false;
}

std::string ExecRemoteCommand(ssh::Connection& conn, int timeout_seconds, std::string_view script, std::stop_token stop) {
    LIBSSH2_CHANNEL* channel = nullptr;
    const auto open_rc = ssh::Retry(conn, stop, timeout_seconds, [&] {
        channel = libssh2_channel_open_session(conn.session);
        return channel ? 0 : libssh2_session_last_errno(conn.session);
    });
    if (open_rc != 0 || !channel) {
        throw std::runtime_error("无法打开监控命令通道");
    }
    struct ChannelGuard {
        LIBSSH2_CHANNEL* ch;
        ~ChannelGuard() { if (ch) libssh2_channel_free(ch); }
    } guard{channel};

    const std::string cmd(script);
    if (ssh::Retry(conn, stop, timeout_seconds, [&] {
            return libssh2_channel_exec(channel, cmd.c_str());
        }) != 0) {
        throw std::runtime_error("执行远程监控探测失败");
    }

    std::string output;
    output.reserve(16384);
    std::array<char, 8192> buffer{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::max(10, timeout_seconds));
    for (;;) {
        ssh::Cancelled(stop);
        const auto rc = libssh2_channel_read_ex(channel, 0, buffer.data(), buffer.size());
        if (rc > 0) {
            if (output.size() + static_cast<std::size_t>(rc) > 512 * 1024) break;
            output.append(buffer.data(), static_cast<std::size_t>(rc));
            continue;
        }
        if (rc == 0 || libssh2_channel_eof(channel)) break;
        if (rc != LIBSSH2_ERROR_EAGAIN) throw std::runtime_error("读取监控输出失败");
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("远程监控采样超时");
        // Drain stderr quietly so channel window never stalls
        char err_buf[1024];
        while (libssh2_channel_read_ex(channel, SSH_EXTENDED_DATA_STDERR, err_buf, sizeof(err_buf)) > 0) {}
        const auto dirs = libssh2_session_block_directions(conn.session);
        ssh::WaitSocket(conn.socket, (dirs & LIBSSH2_SESSION_BLOCK_INBOUND) != 0, (dirs & LIBSSH2_SESSION_BLOCK_OUTBOUND) != 0);
    }
    ssh::Retry(conn, stop, 3, [&] { return libssh2_channel_close(channel); });
    return output;
}

} // namespace

std::string BuildMonitorProbeScript(bool include_docker) {
    std::string script =
        "export LC_ALL=C PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:\"$PATH\";"
        "echo '===HOST==='; uname -srm 2>/dev/null; hostname 2>/dev/null;"
        "echo '===UPTIME==='; cat /proc/uptime 2>/dev/null; cat /proc/loadavg 2>/dev/null;"
        "echo '===CPU==='; grep -E '^cpu[0-9]* ' /proc/stat 2>/dev/null;"
        "echo '===MEM==='; cat /proc/meminfo 2>/dev/null;"
        "echo '===NET==='; cat /proc/net/dev 2>/dev/null;"
        "echo '===DF==='; (df -P -k -x tmpfs -x devtmpfs -x squashfs -x overlay 2>/dev/null || df -P -k 2>/dev/null);"
        "echo '===PS==='; (ps -eo pid,pcpu,rss,comm --sort=-pcpu 2>/dev/null | head -n 26; ps -eo pid,pcpu,rss,comm --sort=-rss 2>/dev/null | head -n 26) || ps -eo pid,pcpu,rss,comm 2>/dev/null | head -n 40;";
    if (include_docker) {
        script +=
            "echo '===DOCKER===';"
            "if command -v docker >/dev/null 2>&1; then "
            "if docker ps -a --no-trunc --format '{{.ID}}\t{{.Names}}\t{{.Image}}\t{{.State}}\t{{.Status}}\t{{.Ports}}' 2>/dev/null; then "
            "echo '===DOCKER_STATS==='; "
            "docker stats --no-stream --no-trunc --format '{{.ID}}\t{{.CPUPerc}}\t{{.MemUsage}}\t{{.MemPerc}}\t{{.NetIO}}' 2>/dev/null || true; "
            "else echo 'DOCKER_ERR:permission_or_daemon'; fi; "
            "else echo 'DOCKER_ERR:not_installed'; fi;";
    }
    return script;
}

void ParseMonitorOutput(std::string_view raw_output, double elapsed_seconds, bool included_docker, MonitorAccumulator& acc) {
    std::map<std::string, std::vector<std::string_view>> sections;
    std::string current_section;
    for (const auto line : SplitLines(raw_output)) {
        const auto trimmed = Trim(line);
        if (trimmed.size() > 6 && trimmed.starts_with("===") && trimmed.ends_with("===")) {
            current_section = std::string(trimmed.substr(3, trimmed.size() - 6));
            sections[current_section];
            continue;
        }
        if (!current_section.empty()) {
            sections[current_section].push_back(line);
        }
    }

    auto& snap = acc.snapshot;

    if (const auto it = sections.find("HOST"); it != sections.end()) {
        if (!it->second.empty()) snap.os_kernel = std::string(Trim(it->second[0]));
        if (it->second.size() >= 2) snap.hostname = std::string(Trim(it->second[1]));
    }

    if (const auto it = sections.find("UPTIME"); it != sections.end()) {
        if (!it->second.empty()) {
            std::istringstream up{std::string(it->second[0])};
            double up_sec = 0.0;
            if (up >> up_sec && up_sec >= 0.0) snap.uptime_seconds = static_cast<std::uint64_t>(up_sec);
        }
        if (it->second.size() >= 2) {
            std::istringstream ld{std::string(it->second[1])};
            ld >> snap.load_1 >> snap.load_5 >> snap.load_15;
        }
    }

    if (const auto it = sections.find("CPU"); it != sections.end()) {
        std::uint32_t cores = 0;
        for (const auto line : it->second) {
            const auto t = Trim(line);
            if (t.starts_with("cpu ")) {
                std::istringstream ss(std::string(t.substr(4)));
                std::uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
                ss >> user >> nice >> sys >> idle >> iowait >> irq >> softirq >> steal;
                const std::uint64_t idle_all = idle + iowait;
                const std::uint64_t total = user + nice + sys + idle_all + irq + softirq + steal;
                if (acc.has_prev_cpu && total > acc.prev_cpu_total) {
                    const auto d_total = total - acc.prev_cpu_total;
                    const auto d_idle = idle_all >= acc.prev_cpu_idle ? (idle_all - acc.prev_cpu_idle) : 0ULL;
                    const double busy = d_total > d_idle ? static_cast<double>(d_total - d_idle) : 0.0;
                    snap.cpu_percent = std::clamp(100.0 * busy / static_cast<double>(d_total), 0.0, 100.0);
                    PushHistory(snap.cpu_history, snap.cpu_percent);
                }
                acc.prev_cpu_total = total;
                acc.prev_cpu_idle = idle_all;
                acc.has_prev_cpu = true;
            } else if (t.starts_with("cpu")) {
                ++cores;
            }
        }
        if (cores > 0) snap.cpu_cores = cores;
    }

    if (const auto it = sections.find("MEM"); it != sections.end()) {
        std::uint64_t mem_total = 0, mem_free = 0, mem_avail = 0, buffers = 0, cached = 0, sreclaim = 0;
        std::uint64_t swap_total = 0, swap_free = 0;
        bool has_avail = false;
        for (const auto line : it->second) {
            const auto colon = line.find(':');
            if (colon == std::string_view::npos) continue;
            const auto key = Trim(line.substr(0, colon));
            std::istringstream val_stream(std::string(Trim(line.substr(colon + 1))));
            std::uint64_t kb = 0;
            if (!(val_stream >> kb)) continue;
            const std::uint64_t bytes = kb * 1024ULL;
            if (key == "MemTotal") mem_total = bytes;
            else if (key == "MemFree") mem_free = bytes;
            else if (key == "MemAvailable") { mem_avail = bytes; has_avail = true; }
            else if (key == "Buffers") buffers = bytes;
            else if (key == "Cached") cached = bytes;
            else if (key == "SReclaimable") sreclaim = bytes;
            else if (key == "SwapTotal") swap_total = bytes;
            else if (key == "SwapFree") swap_free = bytes;
        }
        snap.mem_total_bytes = mem_total;
        snap.mem_cached_bytes = buffers + cached + sreclaim;
        const std::uint64_t effective_avail = has_avail ? mem_avail : std::min(mem_total, mem_free + buffers + cached);
        snap.mem_used_bytes = mem_total > effective_avail ? (mem_total - effective_avail) : 0ULL;
        snap.mem_percent = mem_total > 0 ? std::clamp(100.0 * static_cast<double>(snap.mem_used_bytes) / static_cast<double>(mem_total), 0.0, 100.0) : 0.0;
        if (mem_total > 0) PushHistory(snap.mem_history, snap.mem_percent);

        snap.swap_total_bytes = swap_total;
        snap.swap_used_bytes = swap_total > swap_free ? (swap_total - swap_free) : 0ULL;
        snap.swap_percent = swap_total > 0 ? std::clamp(100.0 * static_cast<double>(snap.swap_used_bytes) / static_cast<double>(swap_total), 0.0, 100.0) : 0.0;
    }

    if (const auto it = sections.find("NET"); it != sections.end()) {
        std::uint64_t total_rx = 0;
        std::uint64_t total_tx = 0;
        std::string best_iface;
        std::uint64_t best_iface_bytes = 0;
        for (const auto line : it->second) {
            const auto colon = line.find(':');
            if (colon == std::string_view::npos) continue;
            const auto iface = Trim(line.substr(0, colon));
            if (iface.empty() || IsIgnoredNetInterface(iface)) continue;
            std::istringstream ss(std::string(Trim(line.substr(colon + 1))));
            std::uint64_t rx_bytes = 0, rx_packets = 0, rx_err = 0, rx_drop = 0, rx_fifo = 0, rx_frame = 0, rx_comp = 0, rx_multi = 0;
            std::uint64_t tx_bytes = 0;
            if (!(ss >> rx_bytes >> rx_packets >> rx_err >> rx_drop >> rx_fifo >> rx_frame >> rx_comp >> rx_multi >> tx_bytes)) continue;
            total_rx += rx_bytes;
            total_tx += tx_bytes;
            if (best_iface.empty() || (rx_bytes + tx_bytes) > best_iface_bytes) {
                best_iface = std::string(iface);
                best_iface_bytes = rx_bytes + tx_bytes;
            }
        }
        snap.primary_interface = best_iface;
        snap.net_rx_total = total_rx;
        snap.net_tx_total = total_tx;
        if (acc.has_prev_net && elapsed_seconds > 0.05) {
            const double drx = total_rx >= acc.prev_net_rx ? static_cast<double>(total_rx - acc.prev_net_rx) : 0.0;
            const double dtx = total_tx >= acc.prev_net_tx ? static_cast<double>(total_tx - acc.prev_net_tx) : 0.0;
            snap.net_rx_bytes_per_sec = drx / elapsed_seconds;
            snap.net_tx_bytes_per_sec = dtx / elapsed_seconds;
            PushHistory(snap.rx_history, snap.net_rx_bytes_per_sec);
            PushHistory(snap.tx_history, snap.net_tx_bytes_per_sec);
        }
        acc.prev_net_rx = total_rx;
        acc.prev_net_tx = total_tx;
        acc.has_prev_net = true;
    }

    if (const auto it = sections.find("DF"); it != sections.end()) {
        std::vector<MountInfo> mounts;
        for (std::size_t i = 0; i < it->second.size(); ++i) {
            const auto line = Trim(it->second[i]);
            if (line.empty() || line.starts_with("Filesystem")) continue;
            std::istringstream ss{std::string(line)};
            std::string fs, cap_str, mount;
            std::uint64_t blocks_kb = 0, used_kb = 0, avail_kb = 0;
            if (!(ss >> fs >> blocks_kb >> used_kb >> avail_kb >> cap_str)) continue;
            std::getline(ss, mount);
            mount = std::string(Trim(mount));
            if (mount.empty() || blocks_kb == 0 || IsPseudoFilesystem(fs, mount)) continue;
            MountInfo info;
            info.filesystem = std::move(fs);
            info.mount_point = std::move(mount);
            info.total_bytes = blocks_kb * 1024ULL;
            info.used_bytes = used_kb * 1024ULL;
            info.avail_bytes = avail_kb * 1024ULL;
            const auto denom = used_kb + avail_kb;
            info.used_percent = denom > 0 ? std::clamp(100.0 * static_cast<double>(used_kb) / static_cast<double>(denom), 0.0, 100.0) : 0.0;
            mounts.push_back(std::move(info));
        }
        std::sort(mounts.begin(), mounts.end(), [](const MountInfo& a, const MountInfo& b) {
            if ((a.mount_point == "/") != (b.mount_point == "/")) return a.mount_point == "/";
            return a.mount_point < b.mount_point;
        });
        snap.mounts = std::move(mounts);
    }

    if (const auto it = sections.find("PS"); it != sections.end()) {
        std::vector<ProcessInfo> procs;
        std::map<int, std::size_t> seen_pids;
        for (const auto raw : it->second) {
            const auto line = Trim(raw);
            if (line.empty() || line.starts_with("PID")) continue;
            std::istringstream ss{std::string(line)};
            ProcessInfo p;
            std::uint64_t rss_kb = 0;
            if (!(ss >> p.pid >> p.cpu_percent >> rss_kb)) continue;
            std::string cmd;
            std::getline(ss, cmd);
            p.command = std::string(Trim(cmd));
            p.rss_bytes = rss_kb * 1024ULL;
            if (p.command.empty()) continue;
            if (const auto existing = seen_pids.find(p.pid); existing != seen_pids.end()) {
                procs[existing->second] = std::move(p);
            } else {
                seen_pids[p.pid] = procs.size();
                procs.push_back(std::move(p));
            }
        }
        snap.processes = std::move(procs);
    }

    if (included_docker) {
        if (const auto it = sections.find("DOCKER"); it != sections.end()) {
            bool saw_err = false;
            std::vector<DockerContainerInfo> containers;
            std::map<std::string, std::size_t> by_id;
            for (const auto raw : it->second) {
                const auto line = Trim(raw);
                if (line.empty()) continue;
                if (line == "DOCKER_ERR:not_installed") {
                    snap.docker_state = DockerState::NotInstalled;
                    snap.containers.clear();
                    saw_err = true;
                    break;
                }
                if (line == "DOCKER_ERR:permission_or_daemon") {
                    snap.docker_state = DockerState::PermissionOrDaemonError;
                    snap.containers.clear();
                    saw_err = true;
                    break;
                }
                const auto cols = SplitTabs(line);
                if (cols.size() < 5) continue;
                DockerContainerInfo c;
                const auto full_id = std::string(Trim(cols[0]));
                c.id = full_id.size() > 12 ? full_id.substr(0, 12) : full_id;
                c.name = std::string(Trim(cols[1]));
                c.image = std::string(Trim(cols[2]));
                c.state = std::string(Trim(cols[3]));
                c.status = std::string(Trim(cols[4]));
                if (cols.size() >= 6) c.ports = std::string(Trim(cols[5]));
                c.cpu_percent = "-";
                c.mem_usage = "-";
                c.mem_percent = "-";
                c.net_io = "-";
                by_id[full_id] = containers.size();
                by_id[c.id] = containers.size();
                containers.push_back(std::move(c));
            }
            if (!saw_err) {
                if (const auto st = sections.find("DOCKER_STATS"); st != sections.end()) {
                    for (const auto raw : st->second) {
                        const auto cols = SplitTabs(Trim(raw));
                        if (cols.size() < 5) continue;
                        const auto id_key = std::string(Trim(cols[0]));
                        auto found = by_id.find(id_key);
                        if (found == by_id.end() && id_key.size() > 12) found = by_id.find(id_key.substr(0, 12));
                        if (found == by_id.end()) continue;
                        auto& target = containers[found->second];
                        target.cpu_percent = std::string(Trim(cols[1]));
                        target.mem_usage = std::string(Trim(cols[2]));
                        target.mem_percent = std::string(Trim(cols[3]));
                        target.net_io = std::string(Trim(cols[4]));
                    }
                }
                snap.docker_state = DockerState::Available;
                snap.containers = std::move(containers);
            }
        }
    }

    snap.connected = true;
    snap.has_data = true;
    snap.error.clear();
    ++snap.sample_seq;
}

std::string FormatHumanBytes(std::uint64_t bytes) {
    constexpr const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    std::size_t idx = 0;
    while (value >= 1024.0 && idx + 1 < std::size(units)) {
        value /= 1024.0;
        ++idx;
    }
    char buf[64]{};
    if (idx == 0) std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    else if (value >= 100.0) std::snprintf(buf, sizeof(buf), "%.0f %s", value, units[idx]);
    else std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[idx]);
    return buf;
}

std::string FormatByteRate(double bytes_per_sec) {
    if (bytes_per_sec < 0.0 || !std::isfinite(bytes_per_sec)) bytes_per_sec = 0.0;
    constexpr const char* units[] = {"B/s", "KB/s", "MB/s", "GB/s"};
    double val = bytes_per_sec;
    std::size_t idx = 0;
    while (val >= 1024.0 && idx + 1 < std::size(units)) {
        val /= 1024.0;
        ++idx;
    }
    char buf[64]{};
    if (idx == 0) std::snprintf(buf, sizeof(buf), "%.0f %s", val, units[idx]);
    else std::snprintf(buf, sizeof(buf), "%.1f %s", val, units[idx]);
    return buf;
}

std::string FormatUptime(std::uint64_t seconds) {
    const auto days = seconds / 86400;
    const auto hours = (seconds % 86400) / 3600;
    const auto minutes = (seconds % 3600) / 60;
    char buf[96]{};
    if (days > 0) std::snprintf(buf, sizeof(buf), "%llu 天 %llu 小时", static_cast<unsigned long long>(days), static_cast<unsigned long long>(hours));
    else if (hours > 0) std::snprintf(buf, sizeof(buf), "%llu 小时 %llu 分钟", static_cast<unsigned long long>(hours), static_cast<unsigned long long>(minutes));
    else std::snprintf(buf, sizeof(buf), "%llu 分钟", static_cast<unsigned long long>(std::max<std::uint64_t>(1, minutes)));
    return buf;
}

std::string FormatUnixPermissions(std::uint32_t mode, bool is_dir, bool is_link) {
    if (mode == 0) return is_dir ? "drwxr-xr-x" : is_link ? "lrwxrwxrwx" : "----------";
    std::string out(10, '-');
    out[0] = is_dir ? 'd' : is_link ? 'l' : '-';
    constexpr std::uint32_t masks[9] = {0400, 0200, 0100, 0040, 0020, 0010, 0004, 0002, 0001};
    constexpr char chars[9] = {'r', 'w', 'x', 'r', 'w', 'x', 'r', 'w', 'x'};
    for (int i = 0; i < 9; ++i) {
        if (mode & masks[i]) out[i + 1] = chars[i];
    }
    if (mode & 04000) out[3] = (mode & 0100) ? 's' : 'S';
    if (mode & 02000) out[6] = (mode & 0010) ? 's' : 'S';
    if (mode & 01000) out[9] = (mode & 0001) ? 't' : 'T';
    return out;
}

MonitorClient::MonitorClient(Session session, Credential credential, std::string pinned_key)
    : session_(std::move(session)), credential_(std::move(credential)), pinned_key_(std::move(pinned_key)) {
    if (pinned_key_.empty()) throw std::runtime_error("实时监控需要已验证终端的主机密钥");
    ssh::Initialize();
    worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
}

MonitorClient::~MonitorClient() {
    Stop();
}

MonitorSnapshot MonitorClient::Snapshot() const {
    const std::lock_guard lock(mutex_);
    return accumulator_.snapshot;
}

void MonitorClient::SetPaused(bool paused) {
    {
        const std::lock_guard lock(mutex_);
        if (paused_ == paused) return;
        paused_ = paused;
        if (!paused_) refresh_requested_ = true;
    }
    wake_.notify_all();
}

bool MonitorClient::IsPaused() const {
    const std::lock_guard lock(mutex_);
    return paused_;
}

void MonitorClient::SetIntervalMs(int interval_ms) {
    {
        const std::lock_guard lock(mutex_);
        interval_ms_ = std::clamp(interval_ms, 1000, 30000);
    }
    wake_.notify_all();
}

void MonitorClient::SetIncludeDocker(bool include_docker) {
    bool wake_now = false;
    {
        const std::lock_guard lock(mutex_);
        if (include_docker_ != include_docker) {
            include_docker_ = include_docker;
            if (include_docker_) {
                refresh_requested_ = true;
                wake_now = true;
            }
        }
    }
    if (wake_now) wake_.notify_all();
}

void MonitorClient::RequestRefresh(bool force_docker) {
    {
        const std::lock_guard lock(mutex_);
        refresh_requested_ = true;
        if (force_docker) force_docker_once_ = true;
    }
    wake_.notify_all();
}

void MonitorClient::Stop() {
    if (worker_.joinable()) {
        worker_.request_stop();
        wake_.notify_all();
        worker_.join();
    }
}

void MonitorClient::Run(std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<ssh::Connection> conn;
    auto last_sample_time = Clock::now();
    bool need_fast_second_sample = true;

    while (!stop.stop_requested()) {
        bool should_docker = false;
        int wait_ms = 3000;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop.stop_requested() || !paused_; });
            if (stop.stop_requested()) break;
            should_docker = include_docker_ || force_docker_once_;
            force_docker_once_ = false;
            refresh_requested_ = false;
            wait_ms = interval_ms_;
        }

        try {
            if (!conn) {
                auto fresh = std::make_unique<ssh::Connection>();
                ssh::Connect(*fresh, session_, stop);
                fresh->session = libssh2_session_init();
                if (!fresh->session) throw std::runtime_error("无法创建监控 SSH 会话");
                libssh2_session_set_blocking(fresh->session, 0);
                if (ssh::Retry(*fresh, stop, session_.timeout_seconds, [&] {
                        return libssh2_session_handshake(fresh->session, fresh->socket);
                    }) != 0) {
                    throw std::runtime_error("监控 SSH 握手失败");
                }
                std::size_t key_size = 0;
                int key_type = 0;
                const auto* key = libssh2_session_hostkey(fresh->session, &key_size, &key_type);
                if (!key || key_size > 65536 || std::string_view(key, key_size) != pinned_key_) {
                    throw std::runtime_error("监控连接主机密钥不一致，已阻止认证");
                }
                ssh::Authenticate(*fresh, credential_, session_.timeout_seconds, stop);
                libssh2_keepalive_config(fresh->session, 1, 20);
                conn = std::move(fresh);
                need_fast_second_sample = true;
            }

            const auto now = Clock::now();
            const double elapsed = std::chrono::duration<double>(now - last_sample_time).count();
            const auto script = BuildMonitorProbeScript(should_docker);
            const auto raw = ExecRemoteCommand(*conn, session_.timeout_seconds, script, stop);
            last_sample_time = Clock::now();

            {
                const std::lock_guard lock(mutex_);
                ParseMonitorOutput(raw, elapsed, should_docker, accumulator_);
            }

            // Right after the initial sample, take one quick delta sample (300ms) so CPU% and Net rate populate immediately!
            if (need_fast_second_sample) {
                need_fast_second_sample = false;
                wait_ms = 300;
            }
        } catch (const std::exception& error) {
            conn.reset();
            if (stop.stop_requested()) break;
            {
                const std::lock_guard lock(mutex_);
                accumulator_.snapshot.connected = false;
                accumulator_.snapshot.error = error.what();
            }
            wait_ms = 4000;
        }

        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] {
            return stop.stop_requested() || refresh_requested_;
        });
    }
}

} // namespace maple
