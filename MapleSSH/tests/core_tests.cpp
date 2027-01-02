#include "model.hpp"
#include "crypto.hpp"
#include "storage.hpp"
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace maple;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Callable> void Rejects(Callable action) {
    bool rejected = false;
    try { action(); } catch (const std::exception&) { rejected = true; }
    Require(rejected, "invalid operation accepted");
}

Session Example() {
    Session session;
    session.id = "test-session";
    session.name = "开发板";
    session.group = "实验室";
    session.host = "172.11.110.100";
    session.port = 35520;
    session.credential_id = "test-credential";
    return session;
}

Credential ExampleCredential() {
    Credential credential; credential.id = "test-credential"; credential.name = "测试凭据"; credential.username = "ies"; credential.password = "ssh-password-sentinel"; return credential;
}

int main(int argc, char** argv) {
    const std::map<std::string, std::function<void()>> tests{
        {"model_roundtrip", [] {
            Vault vault;
            vault.credentials.push_back(ExampleCredential());
            vault.sessions.push_back(Example());
            vault.webdav = {"https://example.test/dav/", "webdav-user", "webdav-secret", "MapleSSH", 25};
            vault.mcp = {"0.0.0.0", 19001};
            const auto restored = ParseVault(SerializeVault(vault));
            Require(restored.schema_version == 3, "vault schema_version lost");
            Require(restored.sessions.at(0).name == "开发板", "unicode session name lost");
            Require(restored.sessions.at(0).port == 35520, "port lost");
            Require(restored.webdav.password == "webdav-secret", "local credential lost");
            Require(restored.webdav.max_backups == 25, "webdav max_backups lost");
            Require(restored.mcp.host == "0.0.0.0" && restored.mcp.port == 19001, "mcp settings lost");
            Require(NormalizeMcpHost(" localhost ") == "127.0.0.1", "localhost normalization failed");
            Require(NormalizeMcpHost("[::1]") == "::1", "ipv6 bracket normalization failed");
            Require(IsLoopbackMcpHost("127.0.0.1") && IsLoopbackMcpHost("::1") && !IsLoopbackMcpHost("0.0.0.0"), "loopback detection failed");
            Require(FormatMcpEndpoint("::1", 18542) == "http://[::1]:18542/mcp", "ipv6 endpoint format failed");
            auto invalid_limit = vault;
            invalid_limit.webdav.max_backups = 0;
            Rejects([&] { SerializeVault(invalid_limit); });
            invalid_limit.webdav.max_backups = MaxBackupLimit + 1;
            Rejects([&] { SerializeVault(invalid_limit); });
            auto invalid_mcp = vault;
            invalid_mcp.mcp.host = "not-an-ip";
            Rejects([&] { SerializeVault(invalid_mcp); });
            invalid_mcp.mcp = {"127.0.0.1", 0};
            Rejects([&] { SerializeVault(invalid_mcp); });
        }},
        {"backup_whitelist", [] {
            Vault vault;
            vault.credentials.push_back(ExampleCredential());
            auto session = Example();
            vault.credentials.at(0).auth = AuthMethod::PrivateKey;
            vault.credentials.at(0).private_key = "private-key-content-sentinel";
            vault.credentials.at(0).passphrase = "key-passphrase-sentinel";
            vault.sessions.push_back(session);
            vault.webdav = {"https://example.test/dav/", "webdav-user-sentinel", "webdav-secret-sentinel", "MapleSSH"};
            const auto payload = SerializeBackup(vault);
            Require(payload.find(vault.credentials.at(0).private_key) != std::string::npos, "private key content omitted");
            Require(payload.find(vault.credentials.at(0).passphrase) != std::string::npos, "key passphrase omitted");
            Require(payload.find("webdav") == std::string::npos, "backup includes WebDAV settings");
            Require(payload.find("\"mcp\"") == std::string::npos, "backup includes MCP settings");
            Require(payload.find("fingerprint") == std::string::npos, "backup includes fingerprint");
            Require(payload.find("known_hosts") == std::string::npos, "backup includes host trust");
            Require(ParseBackup(payload).credentials.at(0).private_key == vault.credentials.at(0).private_key, "backup not restorable");

            // Restore diff comparison & secret redaction check
            const auto identical = CompareVaultsForRestore(vault, vault);
            Require(!identical.HasChanges() && identical.sessions.unchanged == 1 && identical.credentials.unchanged == 1, "identical vaults reported diff");
            Vault local = vault;
            Session local_only = Example();
            local_only.id = "local-only"; local_only.name = "仅本地主机"; local_only.host = "10.0.0.9";
            local.sessions.push_back(local_only);
            local.quick_commands.push_back({"qc-1", "看状态", "uptime"});

            Vault backup = vault;
            backup.sessions.at(0).port = 2222;
            backup.credentials.at(0).password = "super-secret-backup-pw";
            Session added_serial;
            added_serial.id = "ser-backup"; added_serial.name = "开发板串口"; added_serial.protocol = SessionProtocol::Serial;
            added_serial.serial_port = "COM20"; added_serial.baud_rate = 1500000;
            added_serial.serial_auto_login = true; added_serial.serial_username = "root"; added_serial.serial_password = "serial-secret-pw";
            backup.sessions.push_back(added_serial);
            backup.quick_commands.push_back({"qc-1", "看状态", "uptime -p"});

            const auto diff = CompareVaultsForRestore(local, backup);
            Require(diff.HasChanges(), "diff missed changes");
            Require(diff.sessions.added.size() == 1 && diff.sessions.removed.size() == 1 && diff.sessions.modified.size() == 1, "session diff counts wrong");
            Require(diff.credentials.modified.size() == 1 && diff.quick_commands.modified.size() == 1, "credential/quick_command diff counts wrong");
            const auto report = FormatRestoreDiffReport(diff, 10);
            Require(report.find("仅本地主机") != std::string::npos && report.find("开发板串口") != std::string::npos, "report missing session names");
            Require(report.find("super-secret-backup-pw") == std::string::npos, "report leaked SSH password");
            Require(report.find("private-key-content-sentinel") == std::string::npos, "report leaked private key");
            Require(report.find("key-passphrase-sentinel") == std::string::npos, "report leaked passphrase");
            Require(report.find("serial-secret-pw") == std::string::npos, "report leaked serial password");
        }},
        {"invalid_models", [] {
            auto session = Example();
            auto invalid = session;
            invalid.host = "";
            Rejects([&] { ValidateSessions({invalid}); });
            invalid = session;
            invalid.port = 0;
            Rejects([&] { ValidateSessions({invalid}); });
            invalid = session;
            invalid.timeout_seconds = 0;
            Rejects([&] { ValidateSessions({invalid}); });
            Rejects([&] { ValidateSessions({session, session}); });
            Rejects([] { ParseBackup("{not-json}"); });
            Rejects([] { ParseBackup("{\"version\":99,\"sessions\":[]}"); });
            Rejects([] { ParseBackup("{\"version\":1,\"type\":\"maplessh-backup\",\"sessions\":[],\"known_hosts\":[]}"); });
        }},
        {"crypto_roundtrip", [] {
            const auto encrypted = Encrypt("sensitive-private-key", "master-password", "backup");
            Require(Decrypt(encrypted, "master-password", "backup") == "sensitive-private-key", "decrypt failed");
            Require(Encrypt("sensitive-private-key", "master-password", "backup") != encrypted, "encryption reused randomness");
            Rejects([&] { Decrypt(encrypted, "master-password", "vault"); });
        }},
        {"crypto_rejects_damage", [] {
            const auto encrypted = Encrypt("secret", "master-password", "vault");
            Rejects([&] { Decrypt(encrypted, "wrong-password", "vault"); });
            auto damaged = encrypted;
            damaged.at(10) ^= 1;
            Rejects([&] { Decrypt(damaged, "master-password", "vault"); });
            damaged = encrypted;
            damaged.back() ^= 1;
            Rejects([&] { Decrypt(damaged, "master-password", "vault"); });
            damaged.resize(20);
            Rejects([&] { Decrypt(damaged, "master-password", "vault"); });
            Rejects([] { Encrypt("secret", "", "vault"); });
        }},
        {"atomic_storage", [] {
            const auto directory = std::filesystem::temp_directory_path() / ("maplessh-test-" + RandomId());
            std::filesystem::create_directories(directory);
            struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); } } cleanup{directory};
            Storage storage(directory);
            Vault vault;
            vault.credentials.push_back(ExampleCredential());
            vault.sessions.push_back(Example());
            storage.Save(vault);
            Require(storage.Load().sessions.size() == 1, "saved vault unreadable");
            const auto original = ReadBytes(directory / "vault.json");
            storage.SaveRecoveryCopy();
            bool recovery_found = false;
            for (const auto& entry : std::filesystem::directory_iterator(directory)) {
                if (entry.path().filename().string().starts_with("vault.before-restore.")) {
                    Require(ReadBytes(entry.path()) == original, "recovery copy changed vault");
                    recovery_found = true;
                }
            }
            Require(recovery_found, "recovery copy missing");
            auto invalid = vault;
            invalid.sessions.push_back(Example());
            Rejects([&] { storage.Save(invalid); });
            Require(ReadBytes(directory / "vault.json") == original, "failed save changed vault");
        }},
        {"passwordless_portability", [] {
            const auto directory = std::filesystem::temp_directory_path() / ("maplessh-test-" + RandomId());
            struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); } } cleanup{directory};
            Storage source(directory / "source");
            Require(!source.Exists(), "new storage is not empty");
            Vault vault;
            vault.credentials.push_back(ExampleCredential());
            vault.sessions.push_back(Example());
            vault.webdav = {"https://example.test/dav/", "webdav-user", "webdav-secret", "MapleSSH"};
            source.Save(vault);
            Require(Storage(source.Directory()).Load().credentials.at(0).password == vault.credentials.at(0).password, "passwordless restart failed");
            Storage destination(directory / "destination");
            std::filesystem::copy_file(source.Directory() / "vault.json", destination.Directory() / "vault.json");
            const auto restored = destination.Load();
            Require(restored.sessions.at(0).name == vault.sessions.at(0).name, "portable session lost");
            Require(restored.webdav.password == vault.webdav.password, "portable WebDAV credentials lost");
            const Bytes damaged{123};
            WriteAtomic(destination.Directory() / "vault.json", damaged);
            Rejects([&] { destination.Load(); });
            Require(ReadBytes(destination.Directory() / "vault.json") == damaged, "failed load replaced damaged configuration");
        }},
        {"legacy_storage_preserved", [] {
            const auto directory = std::filesystem::temp_directory_path() / ("maplessh-test-" + RandomId());
            Storage storage(directory);
            struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); } } cleanup{directory};
            const auto original = Encrypt(SerializeVault(Vault{}), "legacy-password", "vault");
            WriteAtomic(directory / "vault.msv", original);
            Require(storage.Exists(), "legacy configuration ignored");
            Rejects([&] { storage.Load(); });
            Rejects([&] { storage.Save(Vault{}); });
            Require(!std::filesystem::exists(directory / "vault.json"), "legacy configuration shadowed");
            Require(ReadBytes(directory / "vault.msv") == original, "legacy configuration modified");
        }}
    };
    try {
        if (argc != 2 || !tests.contains(argv[1])) throw std::runtime_error("select a test case");
        tests.at(argv[1])();
        std::cout << argv[1] << " PASS\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
