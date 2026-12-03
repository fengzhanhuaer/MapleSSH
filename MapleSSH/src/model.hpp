#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace maple {
inline constexpr std::size_t MaxFileBytes = 32 * 1024 * 1024;
inline constexpr int DefaultMaxBackups = 10;
inline constexpr int MaxBackupLimit = 100;
enum class AuthMethod { Password, PrivateKey };
enum class SessionProtocol { Ssh, Serial };
struct Credential {
    std::string id;
    std::string name;
    std::string username;
    AuthMethod auth = AuthMethod::Password;
    std::string password;
    std::string private_key;
    std::string passphrase;
};
struct Session {
    std::string id;
    std::string name;
    std::string group;
    std::string host;
    std::uint16_t port = 22;
    std::string credential_id;
    int timeout_seconds = 15;
    SessionProtocol protocol = SessionProtocol::Ssh;
    std::string serial_port;
    std::uint32_t baud_rate = 115200;
    std::uint8_t data_bits = 8;
    std::string parity = "none";
    std::string stop_bits = "1";
    std::string flow_control = "none";
    bool serial_auto_login = false;
    std::string serial_username;
    std::string serial_password;
};
struct WebDavSettings {
    std::string url;
    std::string username;
    std::string password;
    std::string directory = "MapleSSH";
    int max_backups = DefaultMaxBackups;
};
struct QuickCommand {
    std::string id;
    std::string name;
    std::string command;
};
struct Vault {
    std::vector<Session> sessions;
    std::vector<Credential> credentials;
    WebDavSettings webdav;
    std::vector<QuickCommand> quick_commands;
};
void ValidateSessions(const std::vector<Session>& sessions);
void ValidateCredentials(const std::vector<Credential>& credentials);
void ValidateQuickCommands(const std::vector<QuickCommand>& commands);
void ValidateCatalog(const Vault& vault);
const Credential& FindCredential(const Vault& vault, std::string_view id);
void RemoveCredential(Vault& vault, std::string_view id);
Vault RenameGroup(const Vault& vault, std::string_view previous, std::string_view updated);
Session MakeSessionCopy(const Vault& vault, const Session& source);
std::string SerializeVault(const Vault& vault);
Vault ParseVault(std::string_view text);
std::string SerializeBackup(const Vault& vault);
Vault ParseBackup(std::string_view text);
}
