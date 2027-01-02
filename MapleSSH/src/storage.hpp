#pragma once
#include "model.hpp"
#include "crypto.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
namespace maple {
Bytes ReadBytes(const std::filesystem::path& path);
void WriteAtomic(const std::filesystem::path& path, std::span<const std::uint8_t> content);
std::filesystem::path ExecutableDirectory();
class Storage {
public:
    explicit Storage(std::filesystem::path directory);
    bool Exists() const;
    std::optional<std::int64_t> LastModifiedUnixSeconds() const;
    Vault Load() const;
    void Save(const Vault& vault) const;
    void SaveRecoveryCopy() const;
    const std::filesystem::path& Directory() const { return directory_; }
private:
    std::filesystem::path directory_;
};
}
