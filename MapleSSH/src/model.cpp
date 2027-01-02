#include "model.hpp"
#include "crypto.hpp"
#include "command_input.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace maple {
using Json = nlohmann::json;
namespace {
void CheckString(const std::string& value, std::size_t limit, bool required = false) {
    if (value.size() > limit || (required && value.empty()) || value.find('\0') != std::string::npos)
        throw std::runtime_error("配置字段为空、过长或包含无效字符");
}
void ExactFields(const Json& object, const std::set<std::string>& expected) {
    if (!object.is_object() || object.size() != expected.size()) throw std::runtime_error("配置字段不匹配");
    for (const auto& [name, value] : object.items())
        if (!expected.contains(name)) throw std::runtime_error("不支持的配置字段");
}
Json CredentialJson(const Credential& credential) {
    return {{"id", credential.id}, {"name", credential.name}, {"username", credential.username},
        {"auth", credential.auth == AuthMethod::Password ? "password" : "private-key"},
        {"password", credential.password}, {"private_key", credential.private_key}, {"passphrase", credential.passphrase}};
}
Credential ReadCredential(const Json& entry) {
    Credential credential;
    credential.username = entry.at("username").get<std::string>();
    const auto auth = entry.at("auth").get<std::string>();
    if (auth != "password" && auth != "private-key") throw std::runtime_error("不支持的认证方式");
    credential.auth = auth == "password" ? AuthMethod::Password : AuthMethod::PrivateKey;
    credential.password = entry.at("password").get<std::string>();
    credential.private_key = entry.at("private_key").get<std::string>();
    credential.passphrase = entry.at("passphrase").get<std::string>();
    return credential;
}
bool SameCredential(const Credential& first, const Credential& second) {
    return first.username == second.username && first.auth == second.auth && first.password == second.password &&
        first.private_key == second.private_key && first.passphrase == second.passphrase;
}
Json CatalogJson(const Vault& vault, std::string_view type) {
    ValidateCatalog(vault);
    auto sessions = Json::array(); auto credentials = Json::array();
    for (const auto& session : vault.sessions) {
        if (session.protocol == SessionProtocol::Serial) {
            sessions.push_back({
                {"id", session.id},
                {"name", session.name},
                {"group", session.group},
                {"protocol", "serial"},
                {"serial_port", session.serial_port},
                {"baud_rate", session.baud_rate},
                {"data_bits", session.data_bits},
                {"parity", session.parity},
                {"stop_bits", session.stop_bits},
                {"flow_control", session.flow_control},
                {"auto_login", session.serial_auto_login},
                {"username", session.serial_username},
                {"password", session.serial_password}
            });
        } else {
            sessions.push_back({{"id", session.id}, {"name", session.name}, {"group", session.group}, {"host", session.host},
                {"port", session.port}, {"credential_id", session.credential_id}, {"timeout_seconds", session.timeout_seconds}});
        }
    }
    for (const auto& credential : vault.credentials) credentials.push_back(CredentialJson(credential));
    auto commands = Json::array();
    for (const auto& command : vault.quick_commands) commands.push_back({{"id", command.id}, {"name", command.name}, {"command", command.command}});
    return {{"version", 3}, {"type", std::string(type)}, {"sessions", std::move(sessions)}, {"credentials", std::move(credentials)}, {"quick_commands", std::move(commands)}};
}
Json Parse(std::string_view text) {
    if (text.size() > MaxFileBytes) throw std::runtime_error("配置超过 32 MiB");
    return Json::parse(text);
}
Vault ReadCatalog(const Json& object, std::string_view type, bool local) {
    if (!object.at("version").is_number_integer() || (object.at("version") != 1 && object.at("version") != 2 && object.at("version") != 3) ||
        object.at("type").get<std::string>() != type) throw std::runtime_error("不支持的配置格式或版本");
    const bool legacy = object.at("version") == 1;
    std::set<std::string> fields{"version", "type", "sessions"};
    if (!legacy) fields.insert("credentials");
    if (object.at("version") == 3) fields.insert("quick_commands");
    if (local) {
        fields.insert("webdav");
        if (object.contains("mcp")) fields.insert("mcp");
    }
    ExactFields(object, fields);
    Vault vault;
    vault.schema_version = object.at("version").get<int>();
    if (object.at("version") == 3) {
        const auto& commands = object.at("quick_commands");
        if (!commands.is_array() || commands.size() > 200) throw std::runtime_error("快捷命令列表无效或超过 200 条");
        for (const auto& entry : commands) {
            ExactFields(entry, {"id", "name", "command"});
            vault.quick_commands.push_back({entry.at("id").get<std::string>(), entry.at("name").get<std::string>(), entry.at("command").get<std::string>()});
        }
    }
    if (!legacy) {
        const auto& credentials = object.at("credentials");
        if (!credentials.is_array() || credentials.size() > 1000) throw std::runtime_error("凭据列表无效或超过 1000 条");
        for (const auto& entry : credentials) {
            ExactFields(entry, {"id", "name", "username", "auth", "password", "private_key", "passphrase"});
            auto credential = ReadCredential(entry);
            credential.id = entry.at("id").get<std::string>(); credential.name = entry.at("name").get<std::string>();
            vault.credentials.push_back(std::move(credential));
        }
    }
    const auto& sessions = object.at("sessions");
    if (!sessions.is_array() || sessions.size() > 1000) throw std::runtime_error("会话列表无效或超过 1000 条");
    for (const auto& entry : sessions) {
        Session session;
        if (!legacy && entry.is_object() && entry.contains("protocol") && entry.at("protocol") == "serial") {
            const bool has_login_fields = entry.contains("auto_login") || entry.contains("username") || entry.contains("password");
            if (has_login_fields) {
                ExactFields(entry, {"id", "name", "group", "protocol", "serial_port", "baud_rate", "data_bits", "parity", "stop_bits", "flow_control", "auto_login", "username", "password"});
            } else {
                ExactFields(entry, {"id", "name", "group", "protocol", "serial_port", "baud_rate", "data_bits", "parity", "stop_bits", "flow_control"});
            }
            session.protocol = SessionProtocol::Serial;
            session.id = entry.at("id").get<std::string>();
            session.name = entry.at("name").get<std::string>();
            session.group = entry.at("group").get<std::string>();
            session.serial_port = entry.at("serial_port").get<std::string>();
            if (!entry.at("baud_rate").is_number_integer()) throw std::runtime_error("串口波特率无效");
            const auto baud = entry.at("baud_rate").get<std::int64_t>();
            if (baud < 110 || baud > 4000000) throw std::runtime_error("串口波特率须为 110–4000000");
            session.baud_rate = static_cast<std::uint32_t>(baud);
            if (!entry.at("data_bits").is_number_integer()) throw std::runtime_error("串口数据位无效");
            const auto bits = entry.at("data_bits").get<std::int64_t>();
            if (bits < 5 || bits > 8) throw std::runtime_error("串口数据位须为 5–8");
            session.data_bits = static_cast<std::uint8_t>(bits);
            session.parity = entry.at("parity").get<std::string>();
            session.stop_bits = entry.at("stop_bits").get<std::string>();
            session.flow_control = entry.at("flow_control").get<std::string>();
            if (has_login_fields) {
                if (!entry.at("auto_login").is_boolean()) throw std::runtime_error("串口自动登录开关格式无效");
                session.serial_auto_login = entry.at("auto_login").get<bool>();
                session.serial_username = entry.at("username").get<std::string>();
                session.serial_password = entry.at("password").get<std::string>();
            }
            vault.sessions.push_back(std::move(session));
            continue;
        }
        if (legacy) ExactFields(entry, {"id", "name", "group", "host", "port", "username", "auth", "password", "private_key", "passphrase", "timeout_seconds"});
        else ExactFields(entry, {"id", "name", "group", "host", "port", "credential_id", "timeout_seconds"});
        session.protocol = SessionProtocol::Ssh;
        session.id = entry.at("id").get<std::string>(); session.name = entry.at("name").get<std::string>();
        session.group = entry.at("group").get<std::string>(); session.host = entry.at("host").get<std::string>();
        if (!entry.at("port").is_number_integer()) throw std::runtime_error("端口须为 1–65535");
        const auto port = entry.at("port").get<std::int64_t>();
        if (port < 1 || port > 65535) throw std::runtime_error("端口须为 1–65535");
        session.port = static_cast<std::uint16_t>(port);
        if (!entry.at("timeout_seconds").is_number_integer()) throw std::runtime_error("超时值无效");
        const auto timeout = entry.at("timeout_seconds").get<std::int64_t>();
        if (timeout < 1 || timeout > 300) throw std::runtime_error("超时须为 1–300 秒");
        session.timeout_seconds = static_cast<int>(timeout);
        if (legacy) {
            auto credential = ReadCredential(entry);
            const auto found = std::find_if(vault.credentials.begin(), vault.credentials.end(), [&](const auto& existing) { return SameCredential(existing, credential); });
            if (found == vault.credentials.end()) {
                credential.id = RandomId(); credential.name = session.name + " 凭据";
                if (credential.name.size() > 256) credential.name = credential.username + " 凭据";
                if (credential.name.size() > 256) credential.name = "导入凭据 " + std::to_string(vault.credentials.size() + 1);
                session.credential_id = credential.id; vault.credentials.push_back(std::move(credential));
            } else session.credential_id = found->id;
        } else session.credential_id = entry.at("credential_id").get<std::string>();
        vault.sessions.push_back(std::move(session));
    }
    ValidateCatalog(vault);
    return vault;
}
std::string Dump(const Json& object) {
    const auto output = object.dump();
    if (output.size() > MaxFileBytes - 64) throw std::runtime_error("配置超过 32 MiB");
    return output;
}
}
void ValidateSessions(const std::vector<Session>& sessions) {
    if (sessions.size() > 1000) throw std::runtime_error("最多支持 1000 条会话");
    std::set<std::string> identifiers;
    for (const auto& session : sessions) {
        CheckString(session.id, 128, true); CheckString(session.name, 256, true); CheckString(session.group, 256);
        if (session.protocol == SessionProtocol::Serial) {
            CheckString(session.serial_port, 64, true);
            if (std::any_of(session.serial_port.begin(), session.serial_port.end(), [](unsigned char c) { return c <= 32 || c == 127 || c == '\\' || c == '/'; }))
                throw std::runtime_error("串口名称无效（例如 COM3）");
            if (session.baud_rate < 110 || session.baud_rate > 4000000) throw std::runtime_error("串口波特率须为 110–4000000");
            if (session.data_bits < 5 || session.data_bits > 8) throw std::runtime_error("串口数据位须为 5–8");
            if (session.parity != "none" && session.parity != "odd" && session.parity != "even" && session.parity != "mark" && session.parity != "space")
                throw std::runtime_error("不支持的串口校验位设置");
            if (session.stop_bits != "1" && session.stop_bits != "1.5" && session.stop_bits != "2")
                throw std::runtime_error("不支持的串口停止位设置");
            if (session.flow_control != "none" && session.flow_control != "rtscts" && session.flow_control != "dtrdsr" && session.flow_control != "xonxoff")
                throw std::runtime_error("不支持的串口流控设置");
            CheckString(session.serial_username, 256, session.serial_auto_login);
            CheckString(session.serial_password, 4096);
            if (session.serial_username.find_first_of("\r\n") != std::string::npos ||
                session.serial_password.find_first_of("\r\n") != std::string::npos) {
                throw std::runtime_error("串口自动登录用户名或密码不能包含换行符");
            }
        } else {
            CheckString(session.host, 1024, true); CheckString(session.credential_id, 128, true);
            if (std::any_of(session.host.begin(), session.host.end(), [](unsigned char character) { return character <= 32 || character == 127; }))
                throw std::runtime_error("主机地址不能包含空白或控制字符");
            if (!session.port || session.timeout_seconds < 1 || session.timeout_seconds > 300) throw std::runtime_error("连接参数无效");
        }
        if (!identifiers.insert(session.id).second) throw std::runtime_error("会话标识重复");
    }
}
void ValidateCredentials(const std::vector<Credential>& credentials) {
    if (credentials.size() > 1000) throw std::runtime_error("最多支持 1000 条凭据");
    std::set<std::string> identifiers;
    for (const auto& credential : credentials) {
        CheckString(credential.id, 128, true); CheckString(credential.name, 256, true); CheckString(credential.username, 256, true);
        CheckString(credential.password, 65536); CheckString(credential.private_key, 1024 * 1024, credential.auth == AuthMethod::PrivateKey); CheckString(credential.passphrase, 65536);
        if (credential.auth != AuthMethod::Password && credential.auth != AuthMethod::PrivateKey) throw std::runtime_error("不支持的认证方式");
        if (!identifiers.insert(credential.id).second) throw std::runtime_error("凭据标识重复");
    }
}
const Credential& FindCredential(const Vault& vault, std::string_view id) {
    const auto found = std::find_if(vault.credentials.begin(), vault.credentials.end(), [&](const auto& credential) { return credential.id == id; });
    if (found == vault.credentials.end()) throw std::runtime_error("会话引用的凭据不存在，请重新选择凭据");
    return *found;
}
void ValidateCatalog(const Vault& vault) {
    ValidateSessions(vault.sessions); ValidateCredentials(vault.credentials);
    ValidateQuickCommands(vault.quick_commands);
    for (const auto& session : vault.sessions) {
        if (session.protocol == SessionProtocol::Ssh) FindCredential(vault, session.credential_id);
    }
}
void ValidateQuickCommands(const std::vector<QuickCommand>& commands) {
    if (commands.size() > 200) throw std::runtime_error("最多支持 200 条快捷命令");
    std::set<std::string> identifiers;
    for (const auto& command : commands) {
        CheckString(command.id, 128, true); CheckString(command.name, 128, true);
        if (command.name.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("快捷命令名称不能为空");
        if (std::any_of(command.name.begin(), command.name.end(), [](unsigned char character) { return character < 32 || character == 127; }))
            throw std::runtime_error("快捷命令名称不能包含控制字符");
        PrepareCommands(command.command);
        if (!identifiers.insert(command.id).second) throw std::runtime_error("快捷命令标识重复");
    }
}
void RemoveCredential(Vault& vault, std::string_view id) {
    const std::string identifier(id);
    if (std::any_of(vault.sessions.begin(), vault.sessions.end(), [&](const auto& session) { return session.credential_id == identifier; }))
        throw std::runtime_error("该凭据仍被主机使用，请先为相关主机选择其他凭据");
    FindCredential(vault, identifier);
    std::erase_if(vault.credentials, [&](const auto& credential) { return credential.id == identifier; });
}
Vault RenameGroup(const Vault& vault, std::string_view previous, std::string_view updated) {
    CheckString(std::string(updated), 256, true);
    if (updated.find_first_not_of(" \t\r\n") == std::string_view::npos) throw std::runtime_error("分组名称不能为空");
    if (previous != updated && std::any_of(vault.sessions.begin(), vault.sessions.end(), [&](const auto& session) { return session.group == updated; }))
        throw std::runtime_error("已存在同名分组，请使用其他名称");
    auto result = vault; bool found = false;
    for (auto& session : result.sessions) if (session.group == previous) { session.group = updated; found = true; }
    if (!found) throw std::runtime_error("分组不存在");
    ValidateCatalog(result); return result;
}
Session MakeSessionCopy(const Vault& vault, const Session& source) {
    Session copy = source;
    copy.id.clear();
    auto trim_utf8 = [](std::string_view text, std::size_t max_bytes) {
        if (text.size() <= max_bytes) return std::string(text);
        std::size_t len = max_bytes;
        while (len > 0 && (static_cast<unsigned char>(text[len]) & 0xC0) == 0x80) --len;
        return std::string(text.substr(0, len));
    };
    auto name_exists = [&](std::string_view candidate) {
        return std::any_of(vault.sessions.begin(), vault.sessions.end(),
            [&](const auto& session) { return session.name == candidate && session.group == source.group; });
    };
    const std::string base = source.name.empty() ? std::string("会话") : source.name;
    for (int index = 1; index <= 1000; ++index) {
        const std::string suffix = index == 1 ? std::string(" - 副本") : (" - 副本 " + std::to_string(index));
        const std::size_t budget = suffix.size() < 256 ? (256 - suffix.size()) : 0;
        std::string candidate = trim_utf8(base, budget) + suffix;
        if (!name_exists(candidate)) {
            copy.name = std::move(candidate);
            return copy;
        }
    }
    copy.name = trim_utf8(base, 240) + " - 副本";
    return copy;
}
namespace {
std::string SessionSummaryLabel(const Session& s) {
    std::string label;
    if (!s.group.empty()) label += "[" + s.group + "] ";
    label += s.name;
    if (s.protocol == SessionProtocol::Serial) {
        label += " (" + s.serial_port + " · " + std::to_string(s.baud_rate) + ")";
    } else {
        label += " (" + s.host + (s.port != 22 ? (":" + std::to_string(s.port)) : "") + ")";
    }
    return label;
}
bool SessionEqual(const Session& a, const Session& b) {
    return a.id == b.id && a.name == b.name && a.group == b.group && a.protocol == b.protocol &&
        a.host == b.host && a.port == b.port && a.credential_id == b.credential_id && a.timeout_seconds == b.timeout_seconds &&
        a.serial_port == b.serial_port && a.baud_rate == b.baud_rate && a.data_bits == b.data_bits &&
        a.parity == b.parity && a.stop_bits == b.stop_bits && a.flow_control == b.flow_control &&
        a.serial_auto_login == b.serial_auto_login && a.serial_username == b.serial_username && a.serial_password == b.serial_password;
}
std::string SessionChangeDetail(const Session& local, const Session& backup) {
    std::vector<std::string> parts;
    if (local.protocol != backup.protocol) parts.push_back("协议类型");
    if (local.name != backup.name) parts.push_back("名称");
    if (local.group != backup.group) parts.push_back("分组");
    if (local.protocol == SessionProtocol::Ssh && backup.protocol == SessionProtocol::Ssh) {
        if (local.host != backup.host || local.port != backup.port) parts.push_back("地址/端口");
        if (local.credential_id != backup.credential_id) parts.push_back("登录凭据");
        if (local.timeout_seconds != backup.timeout_seconds) parts.push_back("超时");
    } else if (local.protocol == SessionProtocol::Serial && backup.protocol == SessionProtocol::Serial) {
        if (local.serial_port != backup.serial_port || local.baud_rate != backup.baud_rate ||
            local.data_bits != backup.data_bits || local.parity != backup.parity ||
            local.stop_bits != backup.stop_bits || local.flow_control != backup.flow_control) parts.push_back("串口参数");
        if (local.serial_auto_login != backup.serial_auto_login ||
            local.serial_username != backup.serial_username ||
            local.serial_password != backup.serial_password) parts.push_back("自动登录");
    }
    std::string detail;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) detail += "、";
        detail += parts[i];
    }
    return detail.empty() ? std::string("配置已变更") : (detail + "已变更");
}
std::string CredentialSummaryLabel(const Credential& c) {
    return c.name + " (" + c.username + " · " + (c.auth == AuthMethod::Password ? "密码" : "私钥") + ")";
}
bool CredentialEqual(const Credential& a, const Credential& b) {
    return a.id == b.id && a.name == b.name && a.username == b.username && a.auth == b.auth &&
        a.password == b.password && a.private_key == b.private_key && a.passphrase == b.passphrase;
}
std::string CredentialChangeDetail(const Credential& local, const Credential& backup) {
    std::vector<std::string> parts;
    if (local.name != backup.name) parts.push_back("名称");
    if (local.username != backup.username) parts.push_back("用户名");
    if (local.auth != backup.auth) parts.push_back("认证方式");
    if (local.password != backup.password) parts.push_back("密码");
    if (local.private_key != backup.private_key || local.passphrase != backup.passphrase) parts.push_back("私钥/口令");
    std::string detail;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) detail += "、";
        detail += parts[i];
    }
    return detail.empty() ? std::string("内容已变更") : (detail + "已变更");
}
void AppendSectionReport(std::string& out, const char* title, const CatalogSectionDiff& sec, std::size_t max_items) {
    out += "【" + std::string(title) + "】本地 " + std::to_string(sec.local_count) + " 条 → 备份 " + std::to_string(sec.backup_count) + " 条";
    if (!sec.HasChanges()) {
        out += "（无差异）\r\n\r\n";
        return;
    }
    out += "（新增 +" + std::to_string(sec.added.size())
        + "，修改 ~" + std::to_string(sec.modified.size())
        + "，移除 -" + std::to_string(sec.removed.size())
        + "，未变 " + std::to_string(sec.unchanged) + "）\r\n";
    auto dump_list = [&](const char* prefix, const std::vector<std::string>& items) {
        const std::size_t limit = std::min(items.size(), max_items);
        for (std::size_t i = 0; i < limit; ++i) {
            out += "  ";
            out += prefix;
            out += items[i];
            out += "\r\n";
        }
        if (items.size() > limit) {
            out += "  … 其余 " + std::to_string(items.size() - limit) + " 项\r\n";
        }
    };
    dump_list("- [移除] ", sec.removed);
    dump_list("~ [覆盖] ", sec.modified);
    dump_list("+ [新增] ", sec.added);
    out += "\r\n";
}
} // namespace
RestoreDiff CompareVaultsForRestore(const Vault& local, const Vault& backup) {
    RestoreDiff diff;
    diff.sessions.local_count = local.sessions.size();
    diff.sessions.backup_count = backup.sessions.size();
    diff.credentials.local_count = local.credentials.size();
    diff.credentials.backup_count = backup.credentials.size();
    diff.quick_commands.local_count = local.quick_commands.size();
    diff.quick_commands.backup_count = backup.quick_commands.size();

    // Sessions
    for (const auto& b : backup.sessions) {
        const auto it = std::find_if(local.sessions.begin(), local.sessions.end(), [&](const auto& l) { return l.id == b.id; });
        if (it == local.sessions.end()) {
            diff.sessions.added.push_back(SessionSummaryLabel(b));
        } else if (SessionEqual(*it, b)) {
            ++diff.sessions.unchanged;
        } else {
            diff.sessions.modified.push_back(SessionSummaryLabel(b) + " — " + SessionChangeDetail(*it, b));
        }
    }
    for (const auto& l : local.sessions) {
        const auto it = std::find_if(backup.sessions.begin(), backup.sessions.end(), [&](const auto& b) { return b.id == l.id; });
        if (it == backup.sessions.end()) diff.sessions.removed.push_back(SessionSummaryLabel(l));
    }

    // Credentials
    for (const auto& b : backup.credentials) {
        const auto it = std::find_if(local.credentials.begin(), local.credentials.end(), [&](const auto& l) { return l.id == b.id; });
        if (it == local.credentials.end()) {
            diff.credentials.added.push_back(CredentialSummaryLabel(b));
        } else if (CredentialEqual(*it, b)) {
            ++diff.credentials.unchanged;
        } else {
            diff.credentials.modified.push_back(CredentialSummaryLabel(b) + " — " + CredentialChangeDetail(*it, b));
        }
    }
    for (const auto& l : local.credentials) {
        const auto it = std::find_if(backup.credentials.begin(), backup.credentials.end(), [&](const auto& b) { return b.id == l.id; });
        if (it == backup.credentials.end()) diff.credentials.removed.push_back(CredentialSummaryLabel(l));
    }

    // Quick commands
    for (const auto& b : backup.quick_commands) {
        const auto it = std::find_if(local.quick_commands.begin(), local.quick_commands.end(), [&](const auto& l) { return l.id == b.id; });
        if (it == local.quick_commands.end()) {
            diff.quick_commands.added.push_back(b.name);
        } else if (it->name == b.name && it->command == b.command) {
            ++diff.quick_commands.unchanged;
        } else {
            std::string detail = (it->name != b.name && it->command != b.command) ? "名称与命令已变更"
                : (it->name != b.name ? ("原名“" + it->name + "”") : "命令内容已变更");
            diff.quick_commands.modified.push_back(b.name + " — " + detail);
        }
    }
    for (const auto& l : local.quick_commands) {
        const auto it = std::find_if(backup.quick_commands.begin(), backup.quick_commands.end(), [&](const auto& b) { return b.id == l.id; });
        if (it == backup.quick_commands.end()) diff.quick_commands.removed.push_back(l.name);
    }

    return diff;
}
std::string FormatRestoreDiffReport(const RestoreDiff& diff, std::size_t max_items_per_group) {
    std::string out;
    if (!diff.HasChanges()) {
        out = "云端备份与当前本地数据完全一致，执行恢复不会产生任何变更。\r\n\r\n";
    }
    AppendSectionReport(out, "会话", diff.sessions, max_items_per_group);
    AppendSectionReport(out, "凭据", diff.credentials, max_items_per_group);
    AppendSectionReport(out, "快捷命令", diff.quick_commands, max_items_per_group);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}
std::string NormalizeMcpHost(std::string_view host) {
    const auto first = host.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) throw std::runtime_error("MCP 监听 IP 不能为空");
    auto trimmed = host.substr(first, host.find_last_not_of(" \t\r\n") - first + 1);
    if (trimmed.size() >= 2 && trimmed.front() == '[' && trimmed.back() == ']') {
        trimmed = trimmed.substr(1, trimmed.size() - 2);
    }
    if (trimmed.empty() || trimmed.size() > 256 || trimmed.find('\0') != std::string_view::npos) {
        throw std::runtime_error("MCP 监听 IP 格式无效");
    }
    std::string lower(trimmed);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "localhost") return "127.0.0.1";
    in_addr addr4{};
    if (inet_pton(AF_INET, lower.c_str(), &addr4) == 1) {
        char canonical[INET_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET, &addr4, canonical, sizeof(canonical))) return canonical;
        return lower;
    }
    in6_addr addr6{};
    if (inet_pton(AF_INET6, lower.c_str(), &addr6) == 1) {
        char canonical[INET6_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET6, &addr6, canonical, sizeof(canonical))) return canonical;
        return lower;
    }
    throw std::runtime_error("MCP 监听 IP 须为有效的 IPv4 或 IPv6 地址（例如 127.0.0.1、0.0.0.0、::1）");
}
bool IsLoopbackMcpHost(std::string_view host) {
    try {
        const auto normalized = NormalizeMcpHost(host);
        in_addr addr4{};
        if (inet_pton(AF_INET, normalized.c_str(), &addr4) == 1) {
            return (ntohl(addr4.s_addr) >> 24) == 127;
        }
        in6_addr addr6{};
        if (inet_pton(AF_INET6, normalized.c_str(), &addr6) == 1) {
            return IN6_IS_ADDR_LOOPBACK(&addr6) != 0;
        }
    } catch (...) {}
    return false;
}
void ValidateMcpSettings(const McpSettings& settings, bool allow_ephemeral_port) {
    (void)NormalizeMcpHost(settings.host);
    if (!allow_ephemeral_port && settings.port == 0) {
        throw std::runtime_error("MCP 监听端口须为 1–65535");
    }
}
std::string FormatMcpEndpoint(std::string_view host, std::uint16_t port) {
    std::string h(host);
    if (h.find(':') != std::string::npos && !h.starts_with("[")) h = "[" + h + "]";
    return "http://" + h + ":" + std::to_string(port) + "/mcp";
}
std::string SerializeVault(const Vault& vault) {
    CheckString(vault.webdav.url, 8192); CheckString(vault.webdav.username, 1024); CheckString(vault.webdav.password, 65536); CheckString(vault.webdav.directory, 1024);
    if (vault.webdav.max_backups < 1 || vault.webdav.max_backups > MaxBackupLimit) {
        throw std::runtime_error("云端备份保留份数须为 1–100");
    }
    ValidateMcpSettings(vault.mcp);
    const auto mcp_host = NormalizeMcpHost(vault.mcp.host);
    auto object = CatalogJson(vault, "maplessh-vault");
    object["webdav"] = {
        {"url", vault.webdav.url},
        {"username", vault.webdav.username},
        {"password", vault.webdav.password},
        {"directory", vault.webdav.directory},
        {"max_backups", vault.webdav.max_backups}
    };
    object["mcp"] = {
        {"host", mcp_host},
        {"port", vault.mcp.port}
    };
    return Dump(object);
}
Vault ParseVault(std::string_view text) {
    const auto object = Parse(text); auto vault = ReadCatalog(object, "maplessh-vault", true);
    const auto& settings = object.at("webdav");
    if (settings.is_object() && settings.contains("max_backups")) {
        ExactFields(settings, {"url", "username", "password", "directory", "max_backups"});
    } else {
        ExactFields(settings, {"url", "username", "password", "directory"});
    }
    int max_backups = DefaultMaxBackups;
    if (settings.contains("max_backups")) {
        if (!settings.at("max_backups").is_number_integer()) throw std::runtime_error("云端备份保留份数无效");
        const auto value = settings.at("max_backups").get<std::int64_t>();
        if (value < 1 || value > MaxBackupLimit) throw std::runtime_error("云端备份保留份数须为 1–100");
        max_backups = static_cast<int>(value);
    }
    vault.webdav = {
        settings.at("url").get<std::string>(),
        settings.at("username").get<std::string>(),
        settings.at("password").get<std::string>(),
        settings.at("directory").get<std::string>(),
        max_backups
    };
    if (object.contains("mcp")) {
        const auto& mcp = object.at("mcp");
        ExactFields(mcp, {"host", "port"});
        if (!mcp.at("port").is_number_integer()) throw std::runtime_error("MCP 监听端口无效");
        const auto port = mcp.at("port").get<std::int64_t>();
        if (port < 1 || port > 65535) throw std::runtime_error("MCP 监听端口须为 1–65535");
        vault.mcp = {NormalizeMcpHost(mcp.at("host").get<std::string>()), static_cast<std::uint16_t>(port)};
    }
    SerializeVault(vault); return vault;
}
std::string SerializeBackup(const Vault& vault) { return Dump(CatalogJson(vault, "maplessh-backup")); }
Vault ParseBackup(std::string_view text) { return ReadCatalog(Parse(text), "maplessh-backup", false); }
}
