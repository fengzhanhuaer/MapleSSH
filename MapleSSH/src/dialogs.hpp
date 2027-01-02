#pragma once
#include "model.hpp"
#include "updater.hpp"
#include "webdav.hpp"
#include <wx/wx.h>
#include <wx/spinctrl.h>
#include <wx/combobox.h>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
namespace maple {
class QuickCommandDialog : public wxDialog {
public:
    QuickCommandDialog(wxWindow* parent, QuickCommand initial);
    QuickCommand Result() const { return result_; }
private:
    QuickCommand result_;
    wxTextCtrl* name_;
    wxTextCtrl* command_;
};
class CredentialDialog : public wxDialog {
public:
    CredentialDialog(wxWindow* parent, Credential initial);
    Credential Result() const { return result_; }
private:
    Credential result_;
    wxTextCtrl* name_;
    wxTextCtrl* username_;
    wxChoice* auth_;
    wxTextCtrl* password_;
    wxTextCtrl* private_key_;
    wxTextCtrl* passphrase_;
    void Accept(wxCommandEvent& event);
};
class CredentialManagerDialog : public wxDialog {
public:
    CredentialManagerDialog(wxWindow* parent, Vault initial);
    Vault Result() const { return vault_; }
private:
    Vault vault_;
    wxListBox* list_;
    void RefreshList(const std::string& selected = {});
    void Edit(bool create);
};
class SessionDialog : public wxDialog {
public:
    SessionDialog(wxWindow* parent, Session initial, Vault vault, const wxString& title_override = wxEmptyString);
    Session Result() const { return result_; }
    Vault ResultVault() const { return vault_; }
private:
    Session result_;
    Vault vault_;
    wxChoice* protocol_ = nullptr;
    wxTextCtrl* name_ = nullptr;
    wxComboBox* group_ = nullptr;
    wxPanel* ssh_panel_ = nullptr;
    wxTextCtrl* host_ = nullptr;
    wxSpinCtrl* port_ = nullptr;
    wxChoice* credential_ = nullptr;
    wxSpinCtrl* timeout_ = nullptr;
    wxPanel* serial_panel_ = nullptr;
    wxComboBox* serial_port_ = nullptr;
    wxComboBox* baud_rate_ = nullptr;
    wxChoice* data_bits_ = nullptr;
    wxChoice* parity_ = nullptr;
    wxChoice* stop_bits_ = nullptr;
    wxChoice* flow_control_ = nullptr;
    wxCheckBox* serial_auto_login_ = nullptr;
    wxTextCtrl* serial_username_ = nullptr;
    wxTextCtrl* serial_password_ = nullptr;
    wxStaticText* hint_ = nullptr;
    void RefreshCredentials(const std::string& selected);
    void RefreshSerialPorts(const std::string& preferred = {});
    void UpdateProtocolLayout();
    void Accept(wxCommandEvent& event);
};
class WebDavDialog : public wxDialog {
public:
    WebDavDialog(wxWindow* parent, WebDavSettings initial);
    ~WebDavDialog() override;
    WebDavSettings Result() const { return result_; }
private:
    WebDavSettings result_;
    wxTextCtrl* url_;
    wxTextCtrl* username_;
    wxTextCtrl* password_;
    wxTextCtrl* directory_;
    wxSpinCtrl* max_backups_;
    wxButton* test_;
    wxStaticText* test_status_;
    wxTimer test_timer_;
    std::shared_ptr<WebDavClient> test_client_;
    std::future<std::string> test_result_;
    bool closing_ = false;
    WebDavSettings ReadSettings() const;
    void TestLogin();
    void PollTest(wxTimerEvent& event);
    void CancelTest();
};
class BackupManagerDialog : public wxDialog {
public:
    BackupManagerDialog(wxWindow* parent, WebDavSettings settings, std::vector<std::string> names,
        std::optional<std::int64_t> local_modified_unix = std::nullopt, int local_schema_version = 3);
    ~BackupManagerDialog() override;
    std::string SelectedBackup() const { return selected_; }
private:
    struct DeleteOutcome {
        std::vector<std::string> deleted;
        std::string error;
    };
    WebDavSettings settings_;
    std::vector<std::string> names_;
    std::optional<std::int64_t> local_modified_unix_;
    int local_schema_version_ = 3;
    std::string selected_;
    wxStaticText* summary_ = nullptr;
    wxListBox* list_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxButton* restore_btn_ = nullptr;
    wxButton* delete_btn_ = nullptr;
    wxButton* prune_btn_ = nullptr;
    wxButton* close_btn_ = nullptr;
    wxTimer timer_;
    std::shared_ptr<WebDavClient> client_;
    std::future<DeleteOutcome> pending_;
    bool closing_ = false;
    void RefreshList(int prefer_index = 0);
    void UpdateButtons();
    void StartDelete(std::vector<std::string> targets, const wxString& progress_text);
    void PollDelete(wxTimerEvent& event);
    void CancelOrClose();
};
class RestoreConfirmDialog : public wxDialog {
public:
    RestoreConfirmDialog(wxWindow* parent, const std::string& backup_name, const Vault& local, const Vault& backup,
        std::optional<std::int64_t> local_modified_unix = std::nullopt);
};
class McpSettingsDialog : public wxDialog {
public:
    McpSettingsDialog(wxWindow* parent, McpSettings initial, bool running);
    McpSettings Result() const { return result_; }
private:
    McpSettings result_;
    bool running_ = false;
    wxComboBox* host_ = nullptr;
    wxSpinCtrl* port_ = nullptr;
    wxTextCtrl* endpoint_ = nullptr;
    wxStaticText* notice_ = nullptr;
    void UpdatePreview();
};
class UpdateDialog : public wxDialog {
public:
    explicit UpdateDialog(wxWindow* parent);
    ~UpdateDialog() override;
    bool Upgraded() const { return upgraded_; }
    std::string UpgradedVersion() const { return release_.latest_version; }
private:
    enum class Mode { Idle, Checking, Downloading };
    void StartCheck();
    void StartDownload();
    void OnTimer(wxTimerEvent& event);
    void RequestClose();

    wxStaticText* status_label_ = nullptr;
    wxTextCtrl* notes_box_ = nullptr;
    wxGauge* gauge_ = nullptr;
    wxStaticText* progress_label_ = nullptr;
    wxButton* check_btn_ = nullptr;
    wxButton* upgrade_btn_ = nullptr;
    wxButton* browser_btn_ = nullptr;
    wxButton* cancel_btn_ = nullptr;
    wxTimer timer_;

    std::mutex mutex_;
    Mode mode_ = Mode::Idle;
    bool task_done_ = false;
    bool closing_ = false;
    bool upgraded_ = false;
    std::string task_error_;
    std::string stage_text_;
    std::uint64_t downloaded_bytes_ = 0;
    std::uint64_t total_bytes_ = 0;
    ReleaseInfo release_;
    std::filesystem::path staged_path_;
    std::jthread worker_;
};
}
