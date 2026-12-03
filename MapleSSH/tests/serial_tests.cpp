#include "serial_client.hpp"
#include "model.hpp"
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
        Require(ExtractSerialPortName("COM20 USB-SERIAL CH340") == "COM20", "extract COM20 from label");
        Require(ExtractSerialPortName("  com5 - Silicon Labs CP210x ") == "COM5", "normalize com5");
        Require(ExtractSerialPortName("\\\\.\\COM12") == "COM12", "strip device prefix");

        const auto hex_bytes = ParseHexInput("AA 55 01 0D 0A");
        Require(hex_bytes.size() == 5 && static_cast<unsigned char>(hex_bytes[0]) == 0xAA && static_cast<unsigned char>(hex_bytes[4]) == 0x0A, "parse hex bytes");
        Require(ParseHexInput("0xDE,0xAD:0xBE-0xEF").size() == 4, "parse 0x hex separators");
        Rejects([] { ParseHexInput("AA 5"); }, "odd hex digits rejected");
        Rejects([] { ParseHexInput("GG 11"); }, "non-hex rejected");
        Rejects([] { ParseHexInput("   "); }, "empty hex rejected");

        const auto dump = FormatHexDump(std::string_view("Hi\x01", 3));
        Require(dump.find("48 69 01") != std::string::npos && dump.find("|Hi.|") != std::string::npos, "hex dump format");

        bool at_start = true;
        const auto ts1 = ApplyLineTimestamps("boot\r\nok", at_start, "[09:00:00.000] ");
        Require(ts1 == "[09:00:00.000] boot\r\n[09:00:00.000] ok" && !at_start, "timestamp line prefixes");
        const auto ts2 = ApplyLineTimestamps("!\r\n", at_start, "[09:00:01.000] ");
        Require(ts2 == "!\r\n" && at_start, "timestamp preserves mid-line continuation");

        // Serial session roundtrip in Vault & Backup without requiring SSH credentials
        Vault vault;
        Session s;
        s.id = "serial-dev-board";
        s.name = "RK3588 开发板";
        s.group = "串口调试";
        s.protocol = SessionProtocol::Serial;
        s.serial_port = "COM20";
        s.baud_rate = 1500000;
        s.data_bits = 8;
        s.parity = "none";
        s.stop_bits = "1";
        s.flow_control = "xonxoff";
        vault.sessions.push_back(s);
        vault.webdav = {"https://example.test/dav/", "u", "p", "MapleSSH"};

        const auto restored_vault = ParseVault(SerializeVault(vault));
        Require(restored_vault.sessions.size() == 1, "serial session persisted in vault");
        Require(restored_vault.sessions[0].protocol == SessionProtocol::Serial, "protocol preserved");
        Require(restored_vault.sessions[0].serial_port == "COM20" && restored_vault.sessions[0].baud_rate == 1500000, "serial params preserved");
        Require(restored_vault.sessions[0].flow_control == "xonxoff", "flow control preserved");
        Require(FormatSerialSummary(restored_vault.sessions[0]) == "COM20 · 1500000 8N1", "serial summary format");

        const auto restored_backup = ParseBackup(SerializeBackup(vault));
        Require(restored_backup.sessions.size() == 1 && restored_backup.sessions[0].serial_port == "COM20", "serial backup roundtrip");

        auto bad = s;
        bad.baud_rate = 50;
        Rejects([&] { ValidateSessions({bad}); }, "baud < 110 rejected");
        bad = s;
        bad.serial_port = "";
        Rejects([&] { ValidateSessions({bad}); }, "empty serial port rejected");

        // Enumeration should not crash regardless of host hardware
        const auto ports = EnumerateSerialPorts();
        std::cout << "serial_tests PASS (detected " << ports.size() << " local COM port(s))\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
