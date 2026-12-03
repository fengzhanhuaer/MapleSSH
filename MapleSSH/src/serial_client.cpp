#include "serial_client.hpp"
#include <windows.h>
#include <setupapi.h>
#include <initguid.h>
#include <devguid.h>
#include <ntddser.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace maple {
namespace {

std::string WideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) throw std::runtime_error("无效的 UTF-8 串口名称");
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

int ComSortKey(std::string_view name) {
    if (name.size() >= 4 && (name[0] == 'C' || name[0] == 'c') &&
        (name[1] == 'O' || name[1] == 'o') && (name[2] == 'M' || name[2] == 'm')) {
        int num = 0;
        for (std::size_t i = 3; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9') return 1000000;
            num = num * 10 + (name[i] - '0');
        }
        return num;
    }
    return 1000000;
}

std::string CleanFriendlyDescription(std::string friendly, std::string_view port_name) {
    // Strip trailing "(COM20)" if Windows already included it so we display "COM20 USB-SERIAL CH340" cleanly
    const auto suffix = "(" + std::string(port_name) + ")";
    if (const auto pos = friendly.rfind(suffix); pos != std::string::npos) {
        friendly.erase(pos, suffix.size());
    }
    while (!friendly.empty() && (friendly.back() == ' ' || friendly.back() == '-' || friendly.back() == '\t')) friendly.pop_back();
    while (!friendly.empty() && (friendly.front() == ' ' || friendly.front() == '\t')) friendly.erase(friendly.begin());
    return friendly;
}

std::string Win32ErrorMessage(DWORD code) {
    switch (code) {
        case ERROR_FILE_NOT_FOUND: return "找不到该串口，请确认设备已插入";
        case ERROR_ACCESS_DENIED: return "串口已被其他程序占用或无权限访问";
        case ERROR_GEN_FAILURE:
        case ERROR_DEVICE_NOT_CONNECTED:
        case ERROR_BAD_COMMAND: return "串口设备已断开或被拔出";
        case ERROR_INVALID_PARAMETER: return "设备驱动不支持当前的波特率或串口参数";
        default: return "系统错误码 " + std::to_string(code);
    }
}

BYTE ParityCode(std::string_view p) {
    if (p == "odd") return ODDPARITY;
    if (p == "even") return EVENPARITY;
    if (p == "mark") return MARKPARITY;
    if (p == "space") return SPACEPARITY;
    return NOPARITY;
}

BYTE StopBitsCode(std::string_view s) {
    if (s == "1.5") return ONE5STOPBITS;
    if (s == "2") return TWOSTOPBITS;
    return ONESTOPBIT;
}

} // namespace

std::string SerialPortInfo::DisplayLabel() const {
    return description.empty() ? port_name : (port_name + " " + description);
}

std::vector<SerialPortInfo> EnumerateSerialPorts() {
    std::map<std::string, std::string> ports;

    // 1. SetupAPI device enumeration for rich friendly names (e.g. "USB-SERIAL CH340")
    HDEVINFO devs = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_COMPORT, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(devs, idx, &info); ++idx) {
            std::string port_name;
            HKEY key = SetupDiOpenDevRegKey(devs, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
            if (key != INVALID_HANDLE_VALUE) {
                wchar_t buf[128]{};
                DWORD type = 0;
                DWORD bytes = sizeof(buf) - sizeof(wchar_t);
                if (RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) == ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_EXPAND_SZ)) {
                    port_name = WideToUtf8(buf);
                }
                RegCloseKey(key);
            }
            if (port_name.empty()) continue;

            std::string desc;
            wchar_t fbuf[512]{};
            DWORD fbytes = sizeof(fbuf) - sizeof(wchar_t);
            if (SetupDiGetDeviceRegistryPropertyW(devs, &info, SPDRP_FRIENDLYNAME, nullptr, reinterpret_cast<PBYTE>(fbuf), fbytes, nullptr) ||
                SetupDiGetDeviceRegistryPropertyW(devs, &info, SPDRP_DEVICEDESC, nullptr, reinterpret_cast<PBYTE>(fbuf), fbytes, nullptr)) {
                desc = CleanFriendlyDescription(WideToUtf8(fbuf), port_name);
            }
            ports[port_name] = std::move(desc);
        }
        SetupDiDestroyDeviceInfoList(devs);
    }

    // 2. Fallback / supplement from HKLM\HARDWARE\DEVICEMAP\SERIALCOMM (catches virtual/com0com ports)
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
        for (DWORD idx = 0;; ++idx) {
            wchar_t vname[256]{};
            DWORD vname_len = 256;
            wchar_t data[128]{};
            DWORD data_bytes = sizeof(data) - sizeof(wchar_t);
            DWORD type = 0;
            const auto rc = RegEnumValueW(hkey, idx, vname, &vname_len, nullptr, &type, reinterpret_cast<LPBYTE>(data), &data_bytes);
            if (rc != ERROR_SUCCESS) break;
            if (type == REG_SZ) {
                const auto pname = WideToUtf8(data);
                if (!pname.empty() && !ports.contains(pname)) ports[pname] = "";
            }
        }
        RegCloseKey(hkey);
    }

    std::vector<SerialPortInfo> result;
    result.reserve(ports.size());
    for (auto& [name, desc] : ports) {
        result.push_back({name, desc});
    }
    std::sort(result.begin(), result.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) {
        const int ka = ComSortKey(a.port_name);
        const int kb = ComSortKey(b.port_name);
        if (ka != kb) return ka < kb;
        return a.port_name < b.port_name;
    });
    return result;
}

std::string ExtractSerialPortName(std::string_view input) {
    while (!input.empty() && (input.front() == ' ' || input.front() == '\t')) input.remove_prefix(1);
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t')) input.remove_suffix(1);
    if (input.starts_with("\\\\.\\")) input.remove_prefix(4);
    const auto sep = input.find_first_of(" \t-(");
    auto token = sep == std::string_view::npos ? input : input.substr(0, sep);
    std::string out(token);
    if (out.size() >= 4 && (out[0] == 'c' || out[0] == 'C') &&
        (out[1] == 'o' || out[1] == 'O') && (out[2] == 'm' || out[2] == 'M')) {
        out[0] = 'C'; out[1] = 'O'; out[2] = 'M';
    }
    return out;
}

std::string FormatSerialSummary(const Session& session) {
    char p = 'N';
    if (session.parity == "odd") p = 'O';
    else if (session.parity == "even") p = 'E';
    else if (session.parity == "mark") p = 'M';
    else if (session.parity == "space") p = 'S';
    return session.serial_port + " · " + std::to_string(session.baud_rate) + " " +
           std::to_string(session.data_bits) + p + session.stop_bits;
}

std::string ParseHexInput(std::string_view hex_text) {
    std::string digits;
    digits.reserve(hex_text.size());
    for (std::size_t i = 0; i < hex_text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(hex_text[i]);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == '-' || c == ':') continue;
        if (c == '0' && i + 1 < hex_text.size() && (hex_text[i + 1] == 'x' || hex_text[i + 1] == 'X')) {
            ++i;
            continue;
        }
        if (!std::isxdigit(c)) {
            throw std::runtime_error("HEX 发送内容包含无效字符，请输入十六进制字节（如 AA 55 01 0D 0A）");
        }
        digits.push_back(static_cast<char>(c));
    }
    if (digits.empty()) throw std::runtime_error("HEX 发送内容为空");
    if (digits.size() % 2 != 0) throw std::runtime_error("HEX 字节长度为奇数，请补齐两位十六进制（如 0A）");
    auto hex_val = [](char c) -> unsigned char {
        if (c >= '0' && c <= '9') return static_cast<unsigned char>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<unsigned char>(c - 'a' + 10);
        return static_cast<unsigned char>(c - 'A' + 10);
    };
    std::string bytes;
    bytes.reserve(digits.size() / 2);
    for (std::size_t i = 0; i < digits.size(); i += 2) {
        bytes.push_back(static_cast<char>((hex_val(digits[i]) << 4) | hex_val(digits[i + 1])));
    }
    return bytes;
}

std::string FormatHexDump(std::string_view bytes) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(bytes.size() * 4);
    for (std::size_t offset = 0; offset < bytes.size(); offset += 16) {
        const std::size_t chunk = std::min<std::size_t>(16, bytes.size() - offset);
        for (std::size_t i = 0; i < 16; ++i) {
            if (i < chunk) {
                const unsigned char b = static_cast<unsigned char>(bytes[offset + i]);
                out.push_back(hex[b >> 4]);
                out.push_back(hex[b & 0x0F]);
                out.push_back(' ');
            } else {
                out += "   ";
            }
            if (i == 7) out.push_back(' ');
        }
        out += " |";
        for (std::size_t i = 0; i < chunk; ++i) {
            const unsigned char b = static_cast<unsigned char>(bytes[offset + i]);
            out.push_back((b >= 32 && b < 127) ? static_cast<char>(b) : '.');
        }
        out += "|\r\n";
    }
    return out;
}

std::string ApplyLineTimestamps(std::string_view chunk, bool& at_line_start, std::string_view timestamp_prefix) {
    std::string out;
    out.reserve(chunk.size() + 32);
    for (char c : chunk) {
        if (at_line_start && c != '\r' && c != '\n') {
            out += timestamp_prefix;
            at_line_start = false;
        }
        out.push_back(c);
        if (c == '\n') at_line_start = true;
    }
    return out;
}

namespace {
std::string StripAnsiForPrompt(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    bool in_esc = false;
    bool in_csi = false;
    for (unsigned char c : input) {
        if (in_csi) {
            if (c >= 0x40 && c <= 0x7E) { in_csi = false; in_esc = false; }
            continue;
        }
        if (in_esc) {
            if (c == '[') { in_csi = true; continue; }
            in_esc = false;
            continue;
        }
        if (c == 0x1B) { in_esc = true; continue; }
        if (c == '\r' || c == '\n' || c == '\t' || (c >= 32 && c < 127)) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string LowerAsciiCopy(std::string_view s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return r;
}

std::string LastPromptLineLower(std::string_view tail) {
    const auto pos = tail.find_last_of("\r\n");
    auto line = (pos == std::string_view::npos) ? tail : tail.substr(pos + 1);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    return LowerAsciiCopy(line);
}
} // namespace

void SerialAutoLogin::Configure(bool enabled, std::string username, std::string password) {
    enabled_ = enabled && !username.empty();
    username_ = std::move(username);
    password_ = std::move(password);
    Reset();
}

void SerialAutoLogin::Reset() {
    tail_.clear();
    stage_ = Stage::WatchingLogin;
    opened_at_ms_ = 0;
    stage_at_ms_ = 0;
    woke_sent_ = false;
    saw_any_output_ = false;
    paused_on_failure_ = false;
    consecutive_failures_ = 0;
}

void SerialAutoLogin::SetEnabled(bool enabled) {
    enabled_ = enabled && !username_.empty();
    if (enabled_) {
        paused_on_failure_ = false;
        consecutive_failures_ = 0;
        stage_ = Stage::WatchingLogin;
    }
}

SerialAutoLoginAction SerialAutoLogin::OnTick(std::uint64_t now_ms) {
    if (!enabled_ || paused_on_failure_ || username_.empty()) return {};
    if (opened_at_ms_ == 0) opened_at_ms_ = now_ms;
    // If board is already sitting silently at login prompt when COM opens, send one gentle Enter to wake getty.
    if (!saw_any_output_ && !woke_sent_ && now_ms >= opened_at_ms_ + 300) {
        woke_sent_ = true;
        return {"\r", {}};
    }
    if (stage_ == Stage::WaitingPassword && now_ms >= stage_at_ms_ + 12000) {
        stage_ = Stage::WatchingLogin;
    } else if (stage_ == Stage::Cooldown && now_ms >= stage_at_ms_ + 2500) {
        stage_ = Stage::WatchingLogin;
    }
    return {};
}

SerialAutoLoginAction SerialAutoLogin::OnOutput(std::string_view chunk, std::uint64_t now_ms) {
    if (chunk.empty()) return {};
    saw_any_output_ = true;
    if (opened_at_ms_ == 0) opened_at_ms_ = now_ms;
    if (!enabled_ || paused_on_failure_ || username_.empty()) return {};

    tail_ += StripAnsiForPrompt(chunk);
    if (tail_.size() > 512) tail_.erase(0, tail_.size() - 512);

    const auto lower_all = LowerAsciiCopy(tail_);
    if (lower_all.find("login incorrect") != std::string::npos ||
        lower_all.find("authentication failure") != std::string::npos) {
        ++consecutive_failures_;
        tail_.clear();
        stage_ = Stage::WatchingLogin;
        if (consecutive_failures_ >= 2) {
            paused_on_failure_ = true;
            return {{}, "串口自动登录失败（用户名或密码错误），已暂停本次自动登录"};
        }
        return {};
    }

    if (stage_ == Stage::Cooldown) {
        if (now_ms >= stage_at_ms_ + 2500) stage_ = Stage::WatchingLogin;
        else return {};
    }

    const auto line = LastPromptLineLower(tail_);
    if (line.empty()) return {};

    const bool is_shell_prompt =
        (line.ends_with("#") || line.ends_with("$")) &&
        line.find("login:") == std::string::npos &&
        line.find("password:") == std::string::npos;
    if (is_shell_prompt) {
        consecutive_failures_ = 0;
        if (stage_ == Stage::WaitingPassword && now_ms >= stage_at_ms_ + 200) {
            stage_ = Stage::WatchingLogin;
            return {};
        }
    }

    if (stage_ == Stage::WaitingPassword) {
        if (line.ends_with("password:")) {
            tail_.clear();
            stage_ = Stage::Cooldown;
            stage_at_ms_ = now_ms;
            return {password_ + "\r", "串口自动登录：已发送密码"};
        }
        // If board had no password and went straight to a shell prompt, or re-prompted login after timeout
        if (now_ms >= stage_at_ms_ + 12000) {
            stage_ = Stage::WatchingLogin;
        } else {
            return {};
        }
    }

    // WatchingLogin: match "dgri login:", "login:", "username:" while excluding "last login:"
    const bool is_login_prompt =
        ((line == "login:" || line.ends_with(" login:")) && !line.starts_with("last login:") && line.find("last login:") == std::string::npos) ||
        line == "username:" || line.ends_with(" username:");
    if (is_login_prompt) {
        tail_.clear();
        stage_ = Stage::WaitingPassword;
        stage_at_ms_ = now_ms;
        return {username_ + "\r", "串口自动登录：已发送用户名 " + username_};
    }

    return {};
}

SerialClient::SerialClient(Session session) : session_(std::move(session)) {
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

SerialClient::~SerialClient() {
    Stop();
    if (wake_event_) {
        CloseHandle(wake_event_);
        wake_event_ = nullptr;
    }
}

void SerialClient::SignalWake() {
    if (wake_event_) SetEvent(wake_event_);
}

void SerialClient::Start() {
    Stop();
    {
        const std::lock_guard lock(mutex_);
        events_.clear();
        pending_tx_.clear();
        output_history_.clear();
    }
    rx_bytes_.store(0, std::memory_order_relaxed);
    tx_bytes_.store(0, std::memory_order_relaxed);
    line_ctrl_dirty_.store(false, std::memory_order_relaxed);
    pending_break_ms_.store(0, std::memory_order_relaxed);
    worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
}

void SerialClient::Stop() {
    connected_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.request_stop();
        SignalWake();
        worker_.join();
    }
}

bool SerialClient::Send(std::string bytes) {
    {
        const std::lock_guard lock(mutex_);
        if (!connected_.load(std::memory_order_acquire)) return false;
        if (pending_tx_.size() + bytes.size() > 1024 * 1024) {
            throw std::runtime_error("串口待发送队列已满，请稍后再试");
        }
        pending_tx_ += bytes;
    }
    SignalWake();
    return true;
}

void SerialClient::SetDtr(bool enabled) {
    dtr_.store(enabled, std::memory_order_release);
    line_ctrl_dirty_.store(true, std::memory_order_release);
    SignalWake();
}

void SerialClient::SetRts(bool enabled) {
    rts_.store(enabled, std::memory_order_release);
    line_ctrl_dirty_.store(true, std::memory_order_release);
    SignalWake();
}

void SerialClient::SendBreak(int duration_ms) {
    pending_break_ms_.store(std::clamp(duration_ms, 50, 2000), std::memory_order_release);
    SignalWake();
}

void SerialClient::ResetCounters() {
    rx_bytes_.store(0, std::memory_order_relaxed);
    tx_bytes_.store(0, std::memory_order_relaxed);
}

void SerialClient::Post(SerialEvent event) {
    const std::lock_guard lock(mutex_);
    if (event.kind == SerialEventKind::Output) {
        output_history_ += event.text;
        if (output_history_.size() > 4 * 1024 * 1024) {
            output_history_.erase(0, output_history_.size() - 4 * 1024 * 1024);
        }
    }
    events_.push_back(std::move(event));
}

std::vector<SerialEvent> SerialClient::Drain() {
    const std::lock_guard lock(mutex_);
    std::vector<SerialEvent> out;
    out.reserve(events_.size());
    while (!events_.empty()) {
        out.push_back(std::move(events_.front()));
        events_.pop_front();
    }
    return out;
}

std::string SerialClient::OutputSnapshot(std::size_t max_bytes) const {
    const std::lock_guard lock(mutex_);
    const auto start = output_history_.size() > max_bytes ? (output_history_.size() - max_bytes) : 0;
    return output_history_.substr(start);
}

void SerialClient::Run(std::stop_token stop) {
    HANDLE port = INVALID_HANDLE_VALUE;
    HANDLE read_evt = nullptr;
    HANDLE write_evt = nullptr;
    struct Cleanup {
        HANDLE& port;
        HANDLE& r;
        HANDLE& w;
        ~Cleanup() {
            if (port != INVALID_HANDLE_VALUE) { CancelIoEx(port, nullptr); CloseHandle(port); port = INVALID_HANDLE_VALUE; }
            if (r) { CloseHandle(r); r = nullptr; }
            if (w) { CloseHandle(w); w = nullptr; }
        }
    } cleanup{port, read_evt, write_evt};

    try {
        Post({SerialEventKind::State, "正在打开 " + FormatSerialSummary(session_)});
        const std::wstring dev_path = L"\\\\.\\" + Utf8ToWide(session_.serial_port);
        port = CreateFileW(dev_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (port == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("打开串口 " + session_.serial_port + " 失败：" + Win32ErrorMessage(GetLastError()));
        }

        SetupComm(port, 65536, 65536);

        DCB dcb{};
        dcb.DCBlength = sizeof(dcb);
        if (!GetCommState(port, &dcb)) {
            throw std::runtime_error("读取串口参数失败：" + Win32ErrorMessage(GetLastError()));
        }
        dcb.BaudRate = session_.baud_rate;
        dcb.ByteSize = session_.data_bits;
        dcb.Parity = ParityCode(session_.parity);
        dcb.fParity = (dcb.Parity != NOPARITY) ? TRUE : FALSE;
        dcb.StopBits = StopBitsCode(session_.stop_bits);
        dcb.fBinary = TRUE;
        dcb.fAbortOnError = FALSE;
        dcb.fOutxCtsFlow = (session_.flow_control == "rtscts") ? TRUE : FALSE;
        dcb.fRtsControl = (session_.flow_control == "rtscts") ? RTS_CONTROL_HANDSHAKE : (rts_.load() ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE);
        dcb.fOutxDsrFlow = (session_.flow_control == "dtrdsr") ? TRUE : FALSE;
        dcb.fDtrControl = (session_.flow_control == "dtrdsr") ? DTR_CONTROL_HANDSHAKE : (dtr_.load() ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE);
        dcb.fDsrSensitivity = FALSE;
        dcb.fOutX = (session_.flow_control == "xonxoff") ? TRUE : FALSE;
        dcb.fInX = (session_.flow_control == "xonxoff") ? TRUE : FALSE;
        dcb.fTXContinueOnXoff = TRUE;
        if (!SetCommState(port, &dcb)) {
            throw std::runtime_error("配置串口参数失败：" + Win32ErrorMessage(GetLastError()));
        }

        COMMTIMEOUTS timeouts{};
        timeouts.ReadIntervalTimeout = MAXDWORD;
        timeouts.ReadTotalTimeoutMultiplier = 0;
        timeouts.ReadTotalTimeoutConstant = 0;
        timeouts.WriteTotalTimeoutMultiplier = 0;
        timeouts.WriteTotalTimeoutConstant = 3000;
        SetCommTimeouts(port, &timeouts);
        PurgeComm(port, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT);

        read_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        write_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!read_evt || !write_evt) throw std::runtime_error("无法创建串口异步事件");

        connected_.store(true, std::memory_order_release);
        Post({SerialEventKind::State, "已打开 (" + FormatSerialSummary(session_) + ")"});

        std::array<char, 8192> rx_buf{};
        OVERLAPPED rx_ov{};
        rx_ov.hEvent = read_evt;
        bool read_pending = false;

        while (!stop.stop_requested()) {
            // Apply DTR / RTS toggles if changed
            if (line_ctrl_dirty_.exchange(false, std::memory_order_acq_rel)) {
                if (session_.flow_control != "dtrdsr") {
                    EscapeCommFunction(port, dtr_.load() ? SETDTR : CLRDTR);
                }
                if (session_.flow_control != "rtscts") {
                    EscapeCommFunction(port, rts_.load() ? SETRTS : CLRRTS);
                }
            }

            // Send hardware Break if requested
            if (const int brk = pending_break_ms_.exchange(0, std::memory_order_acq_rel); brk > 0) {
                SetCommBreak(port);
                Sleep(static_cast<DWORD>(brk));
                ClearCommBreak(port);
            }

            // Flush queued outgoing bytes
            std::string to_send;
            {
                const std::lock_guard lock(mutex_);
                to_send.swap(pending_tx_);
            }
            if (!to_send.empty()) {
                std::size_t sent_offset = 0;
                while (sent_offset < to_send.size() && !stop.stop_requested()) {
                    OVERLAPPED tx_ov{};
                    tx_ov.hEvent = write_evt;
                    ResetEvent(write_evt);
                    DWORD written = 0;
                    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(4096, to_send.size() - sent_offset));
                    if (!WriteFile(port, to_send.data() + sent_offset, chunk, &written, &tx_ov)) {
                        const DWORD err = GetLastError();
                        if (err != ERROR_IO_PENDING) {
                            throw std::runtime_error("串口写入失败：" + Win32ErrorMessage(err));
                        }
                        HANDLE wait_tx[2] = {write_evt, wake_event_};
                        for (;;) {
                            const DWORD w = WaitForMultipleObjects(2, wait_tx, FALSE, 500);
                            if (stop.stop_requested()) { CancelIoEx(port, &tx_ov); break; }
                            if (w == WAIT_OBJECT_0) {
                                if (!GetOverlappedResult(port, &tx_ov, &written, FALSE)) {
                                    throw std::runtime_error("串口发送中断：" + Win32ErrorMessage(GetLastError()));
                                }
                                break;
                            }
                        }
                    }
                    sent_offset += written;
                    tx_bytes_.fetch_add(written, std::memory_order_relaxed);
                }
            }

            if (stop.stop_requested()) break;

            // Start overlapped read if none in flight
            if (!read_pending) {
                // First drain any already-buffered bytes immediately (fast path for high baud like 1500000!)
                DWORD errors = 0;
                COMSTAT stat{};
                if (!ClearCommError(port, &errors, &stat)) {
                    throw std::runtime_error("串口状态异常：" + Win32ErrorMessage(GetLastError()));
                }
                const DWORD to_read = stat.cbInQue > 0
                    ? std::min<DWORD>(stat.cbInQue, static_cast<DWORD>(rx_buf.size()))
                    : 1;
                ResetEvent(read_evt);
                rx_ov = OVERLAPPED{};
                rx_ov.hEvent = read_evt;
                DWORD got = 0;
                if (ReadFile(port, rx_buf.data(), to_read, &got, &rx_ov)) {
                    if (got > 0) {
                        rx_bytes_.fetch_add(got, std::memory_order_relaxed);
                        Post({SerialEventKind::Output, std::string(rx_buf.data(), got)});
                        continue;
                    }
                } else {
                    const DWORD err = GetLastError();
                    if (err == ERROR_IO_PENDING) {
                        read_pending = true;
                    } else {
                        throw std::runtime_error("串口读取失败：" + Win32ErrorMessage(err));
                    }
                }
            }

            // Wait for incoming byte OR wake event (new TX / DTR / RTS / Break / Stop)
            HANDLE handles[2] = {read_evt, wake_event_};
            const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, 120);
            if (waited == WAIT_OBJECT_0) {
                DWORD got = 0;
                if (!GetOverlappedResult(port, &rx_ov, &got, FALSE)) {
                    throw std::runtime_error("串口连接中断：" + Win32ErrorMessage(GetLastError()));
                }
                read_pending = false;
                if (got > 0) {
                    rx_bytes_.fetch_add(got, std::memory_order_relaxed);
                    Post({SerialEventKind::Output, std::string(rx_buf.data(), got)});
                }
            } else if (waited == WAIT_TIMEOUT && !read_pending) {
                // Check port health periodically
                DWORD errors = 0;
                COMSTAT stat{};
                if (!ClearCommError(port, &errors, &stat)) {
                    throw std::runtime_error("串口设备已断开：" + Win32ErrorMessage(GetLastError()));
                }
            }
        }

        connected_.store(false, std::memory_order_release);
        Post({SerialEventKind::State, "串口已关闭"});
    } catch (const std::exception& error) {
        connected_.store(false, std::memory_order_release);
        Post({SerialEventKind::State, stop.stop_requested() ? "串口已关闭" : error.what()});
    }
}

} // namespace maple
