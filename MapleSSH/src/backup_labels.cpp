#include "backup_labels.hpp"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <string_view>

namespace maple {
namespace {
constexpr std::uint64_t FileTimeUnixEpoch = 116444736000000000ULL;
constexpr std::uint64_t FileTimeTicksPerSecond = 10000000ULL;

bool ParseBackupUtcSystemTime(std::string_view name, SYSTEMTIME& utc, FILETIME& ft_utc) {
    constexpr std::string_view prefix = "maplessh-";
    constexpr std::string_view extension = ".msb";
    if (name.size() != prefix.size() + 16 + 1 + 32 + extension.size() || !name.starts_with(prefix) || !name.ends_with(extension)) return false;
    const auto timestamp = name.substr(prefix.size(), 16);
    const auto identifier = name.substr(prefix.size() + 17, 32);
    if (timestamp[8] != 'T' || timestamp[15] != 'Z' || name[prefix.size() + 16] != '-') return false;
    for (std::size_t index = 0; index < timestamp.size(); ++index) {
        if (index != 8 && index != 15 && (timestamp[index] < '0' || timestamp[index] > '9')) return false;
    }
    if (!std::all_of(identifier.begin(), identifier.end(), [](char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F');
    })) return false;
    const auto number = [&](std::size_t offset, std::size_t count) {
        unsigned int value = 0;
        for (std::size_t index = offset; index < offset + count; ++index) value = value * 10 + timestamp[index] - '0';
        return static_cast<WORD>(value);
    };
    utc = SYSTEMTIME{};
    utc.wYear = number(0, 4); utc.wMonth = number(4, 2); utc.wDay = number(6, 2);
    utc.wHour = number(9, 2); utc.wMinute = number(11, 2); utc.wSecond = number(13, 2);
    return SystemTimeToFileTime(&utc, &ft_utc) != 0;
}

std::string LocalBackupTime(std::string_view name) {
    SYSTEMTIME utc{};
    FILETIME validated{};
    if (!ParseBackupUtcSystemTime(name, utc, validated)) return {};
    SYSTEMTIME local{};
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    char label[32]{};
    std::snprintf(label, sizeof(label), "%04u-%02u-%02u %02u:%02u:%02u", static_cast<unsigned int>(local.wYear),
        static_cast<unsigned int>(local.wMonth), static_cast<unsigned int>(local.wDay), static_cast<unsigned int>(local.wHour),
        static_cast<unsigned int>(local.wMinute), static_cast<unsigned int>(local.wSecond));
    return label;
}
}
std::optional<std::int64_t> BackupTimestampUnixSeconds(std::string_view name) {
    SYSTEMTIME utc{};
    FILETIME ft{};
    if (!ParseBackupUtcSystemTime(name, utc, ft)) return std::nullopt;
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    if (uli.QuadPart < FileTimeUnixEpoch) return std::nullopt;
    return static_cast<std::int64_t>((uli.QuadPart - FileTimeUnixEpoch) / FileTimeTicksPerSecond);
}
std::string FormatUnixSecondsLocal(std::int64_t unix_seconds) {
    if (unix_seconds < 0) return {};
    ULARGE_INTEGER uli{};
    uli.QuadPart = FileTimeUnixEpoch + static_cast<std::uint64_t>(unix_seconds) * FileTimeTicksPerSecond;
    FILETIME ft{};
    ft.dwLowDateTime = uli.LowPart;
    ft.dwHighDateTime = uli.HighPart;
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    char label[32]{};
    std::snprintf(label, sizeof(label), "%04u-%02u-%02u %02u:%02u:%02u", static_cast<unsigned int>(local.wYear),
        static_cast<unsigned int>(local.wMonth), static_cast<unsigned int>(local.wDay), static_cast<unsigned int>(local.wHour),
        static_cast<unsigned int>(local.wMinute), static_cast<unsigned int>(local.wSecond));
    return label;
}
std::string FormatRelativeTimeDelta(std::int64_t seconds_abs) {
    if (seconds_abs < 0) seconds_abs = -seconds_abs;
    if (seconds_abs < 60) return std::to_string(seconds_abs) + " 秒";
    const auto minutes = seconds_abs / 60;
    if (minutes < 60) return std::to_string(minutes) + " 分钟";
    const auto hours = minutes / 60;
    const auto rem_min = minutes % 60;
    if (hours < 24) {
        return rem_min > 0 ? (std::to_string(hours) + " 小时 " + std::to_string(rem_min) + " 分钟")
                           : (std::to_string(hours) + " 小时");
    }
    const auto days = hours / 24;
    const auto rem_hours = hours % 24;
    return rem_hours > 0 ? (std::to_string(days) + " 天 " + std::to_string(rem_hours) + " 小时")
                         : (std::to_string(days) + " 天");
}
std::vector<std::string> BackupLabels(const std::vector<std::string>& names) {
    std::vector<std::string> labels;
    std::map<std::string, std::size_t> totals;
    for (const auto& name : names) {
        auto label = LocalBackupTime(name);
        if (label.empty()) label = name;
        ++totals[label]; labels.push_back(std::move(label));
    }
    std::map<std::string, std::size_t> occurrences;
    for (auto& label : labels) {
        if (totals.at(label) > 1) {
            const auto occurrence = ++occurrences[label];
            label += "（备份 " + std::to_string(occurrence) + "）";
        }
    }
    return labels;
}
}
