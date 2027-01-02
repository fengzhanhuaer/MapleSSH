#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace maple {
std::vector<std::string> BackupLabels(const std::vector<std::string>& names);
std::optional<std::int64_t> BackupTimestampUnixSeconds(std::string_view name);
std::string FormatUnixSecondsLocal(std::int64_t unix_seconds);
std::string FormatRelativeTimeDelta(std::int64_t seconds_abs);
}
