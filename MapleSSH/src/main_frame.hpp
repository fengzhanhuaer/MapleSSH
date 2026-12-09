#pragma once
#include "model.hpp"
#include "storage.hpp"
#include "host_keys.hpp"
#include "ssh_client.hpp"
#include "serial_client.hpp"
#include "terminal.hpp"
#include "mcp_server.hpp"
#include "file_browser.hpp"
#include "monitor_panel.hpp"
#include "webdav.hpp"
#include <wx/wx.h>
#include <wx/aui/auibook.h>
#include <wx/choice.h>
#include <wx/spinctrl.h>
#include <wx/treectrl.h>
#include <wx/scrolwin.h>
#include <wx/splitter.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <thread>

namespace maple {
class MainFrame : public wxFrame {
public:
    MainFrame(Storage storage, Vault vault, std::function<void(std::filesystem::path)> on_relaunch = {});
    ~MainFrame() override;
private:
    struct Tab {
        Session session;
        wxPanel* page = nullptr;
        TerminalPanel* terminal = nullptr;
        wxTextCtrl* command = nullptr;
        wxScrolledWindow* shortcuts = nullptr;
        wxSplitterWindow* workbench_splitter = nullptr;
        wxWindow* terminal_area = nullptr;
        wxAuiNotebook* bottom_book = nullptr;
        FileBrowserPanel* files_panel = nullptr;
        SystemMonitorPanel* monitor_panel = nullptr;
        DockerMonitorPanel* docker_panel = nullptr;
        wxPanel* docker_page = nullptr;
        int bottom_height = 285;
        std::deque<std::string> cmd_history;
        int history_cursor = -1;
        bool last_online_icon = false;
        std::unique_ptr<SshClient> client;
        std::unique_ptr<SerialClient> serial_client;

        // Serial debug options
        bool serial_hex_display = false;
        bool serial_timestamps = false;
        bool serial_local_echo = false;
        bool serial_hex_send = false;
        bool serial_auto_send = false;
        bool serial_at_line_start = true;
        int serial_line_ending = 0; // 0=\r\n, 1=\n, 2=\r, 3=none
        int serial_auto_ms = 1000;
        std::chrono::steady_clock::time_point next_auto_send{};
        wxStaticText* serial_stats = nullptr;
        wxCheckBox* serial_auto_login_cb = nullptr;
        SerialAutoLogin auto_login;
        std::uint64_t last_rx_shown = UINT64_MAX;
        std::uint64_t last_tx_shown = UINT64_MAX;

        bool IsSerial() const { return session.protocol == SessionProtocol::Serial; }
        bool IsConnected() const {
            return IsSerial() ? (serial_client && serial_client->Connected()) : (client && client->Connected());
        }
        bool SendBytes(std::string bytes) {
            return IsSerial() ? (serial_client && serial_client->Send(std::move(bytes)))
                              : (client && client->Send(std::move(bytes)));
        }
        std::string OutputSnapshot(std::size_t max_bytes) const {
            if (IsSerial()) return serial_client ? serial_client->OutputSnapshot(max_bytes) : std::string{};
            return client ? client->OutputSnapshot(max_bytes) : std::string{};
        }
        void StopConnection() {
            if (serial_client) serial_client->Stop();
            if (client) client->Stop();
        }
    };
    enum class JobKind { Save, Backup, List, Download };
    struct Job {
        JobKind kind;
        std::atomic<bool> done{false};
        std::string error;
        std::string name;
        Vault vault;
        std::vector<std::string> names;
        Vault restored;
        PruneResult prune;
        std::shared_ptr<WebDavClient> client;
    };
    struct McpFileJob {
        std::string session_id;
        std::shared_ptr<SftpClient> client;
        std::string backend_id;
        std::string state = "awaiting_approval";
        std::string error;
        wxDialog* approval = nullptr;
    };

    void BuildTree();
    void UpdateSessionIcons();
    void ToggleSidebar();
    void ToggleMcp();
    void ConfigureMcp();
    void ToggleFiles();
    void CheckForUpdates();
    std::string InvokeMcpUi(std::function<std::string()> work);
    std::string McpListSessions();
    std::string McpSessionStatus(std::string_view id);
    std::string McpSendInput(std::string_view id, std::string_view text);
    std::string McpReadOutput(std::string_view id, std::size_t max_bytes);
    std::string McpDisconnect(std::string_view id);
    std::string McpConnect(std::string_view id);
    std::string McpFiles(std::string_view tool, std::string_view arguments);
    void CancelMcpApprovals();
    std::string SelectedId() const;
    void Edit(bool create, SessionProtocol default_protocol = SessionProtocol::Ssh);
    void Duplicate();
    void Delete();
    void TreeMenu(wxTreeEvent& event);
    void RenameSelectedGroup();
    void ManageCredentials();
    void ConnectTab(Tab& tab, const Session& session);
    void ConnectSelected();
    void BuildTabWorkbench(Tab& tab);
    void RefreshQuickCommands();
    void EditQuickCommand(const std::string& id, const std::string& initial = {});
    void DeleteQuickCommand(const std::string& id);
    bool ExecuteCommands(Tab& tab, std::string_view text, bool confirm_multiline);
    void SaveSerialLog(Tab& tab);
    Tab* ActiveTab();
    void Settings();
    void Backup();
    void Restore();
    void StartDownload(const std::string& name);
    void Save(Vault updated, bool recovery_copy = false);
    void Launch(const std::shared_ptr<Job>& job, std::function<void(Job&)> work);
    void Poll(wxTimerEvent& event);
    void CompleteJob();
    void Close(wxCloseEvent& event);
    void ShowError(const std::exception& error);

    Storage storage_;
    Vault vault_;
    HostKeys keys_;
    std::function<void(std::filesystem::path)> on_relaunch_;
    wxSplitterWindow* sidebar_splitter_ = nullptr;
    wxPanel* sidebar_panel_ = nullptr;
    wxTextCtrl* search_box_ = nullptr;
    std::string search_filter_;
    int sidebar_width_ = 250;
    wxTreeCtrl* tree_ = nullptr;
    std::map<std::string, wxTreeItemId> session_tree_items_;
    wxAuiNotebook* notebook_ = nullptr;
    wxTimer timer_;
    std::vector<std::unique_ptr<Tab>> tabs_;
    std::shared_ptr<Job> job_;
    std::jthread background_;
    bool polling_ = false;
    bool mcp_enabled_ = false;
    bool files_visible_ = true;
    bool relaunching_for_update_ = false;
    std::unique_ptr<McpServer> mcp_server_;
    std::atomic<bool> mcp_accepting_{false};
    std::map<std::string, McpFileJob> mcp_file_jobs_;
};
}
