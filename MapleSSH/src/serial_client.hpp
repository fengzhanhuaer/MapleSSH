#pragma once
#include "model.hpp"
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace maple {

struct SerialPortInfo {
    std::string port_name;   // e.g. "COM20"
    std::string description; // e.g. "USB-SERIAL CH340"
    std::string DisplayLabel() const;
};

enum class SerialEventKind { Output, State };

struct SerialEvent {
    SerialEventKind kind;
    std::string text;
};

std::vector<SerialPortInfo> EnumerateSerialPorts();
std::string ExtractSerialPortName(std::string_view input);
std::string FormatSerialSummary(const Session& session);
std::string ParseHexInput(std::string_view hex_text);
std::string FormatHexDump(std::string_view bytes);
std::string ApplyLineTimestamps(std::string_view chunk, bool& at_line_start, std::string_view timestamp_prefix);

struct SerialAutoLoginAction {
    std::string send_bytes;
    std::string status_notice;
};

class SerialAutoLogin final {
public:
    void Configure(bool enabled, std::string username, std::string password);
    void Reset();
    void SetEnabled(bool enabled);
    bool Enabled() const { return enabled_; }
    SerialAutoLoginAction OnOutput(std::string_view chunk, std::uint64_t now_ms);
    SerialAutoLoginAction OnTick(std::uint64_t now_ms);

private:
    enum class Stage { WatchingLogin, WaitingPassword, Cooldown };
    bool enabled_ = false;
    bool paused_on_failure_ = false;
    bool woke_sent_ = false;
    bool saw_any_output_ = false;
    std::string username_;
    std::string password_;
    std::string tail_;
    Stage stage_ = Stage::WatchingLogin;
    std::uint64_t opened_at_ms_ = 0;
    std::uint64_t stage_at_ms_ = 0;
    int consecutive_failures_ = 0;
};

class SerialClient final {
public:
    explicit SerialClient(Session session);
    ~SerialClient();

    void Start();
    void Stop();
    bool Send(std::string bytes);
    void SetDtr(bool enabled);
    void SetRts(bool enabled);
    void SendBreak(int duration_ms = 250);

    std::vector<SerialEvent> Drain();
    std::string OutputSnapshot(std::size_t max_bytes = 64 * 1024) const;
    bool Connected() const { return connected_.load(std::memory_order_acquire); }
    std::uint64_t RxBytes() const { return rx_bytes_.load(std::memory_order_relaxed); }
    std::uint64_t TxBytes() const { return tx_bytes_.load(std::memory_order_relaxed); }
    void ResetCounters();

private:
    void Run(std::stop_token stop);
    void Post(SerialEvent event);
    void SignalWake();

    Session session_;
    std::jthread worker_;
    mutable std::mutex mutex_;
    std::deque<SerialEvent> events_;
    std::string pending_tx_;
    std::string output_history_;
    void* wake_event_ = nullptr;
    std::atomic<bool> connected_{false};
    std::atomic<bool> dtr_{true};
    std::atomic<bool> rts_{true};
    std::atomic<bool> line_ctrl_dirty_{false};
    std::atomic<int> pending_break_ms_{0};
    std::atomic<std::uint64_t> rx_bytes_{0};
    std::atomic<std::uint64_t> tx_bytes_{0};
};

} // namespace maple
