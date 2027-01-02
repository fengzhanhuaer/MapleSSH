#include "dialogs.hpp"
#include "backup_labels.hpp"
#include "crypto.hpp"
#include "mcp_server.hpp"
#include "monitor_client.hpp"
#include "serial_client.hpp"
#include "storage.hpp"
#include "ui_theme.hpp"
#include "webdav.hpp"
#include <wx/clipbrd.h>
#include <wx/filedlg.h>
#include <wx/choice.h>
#include <wx/utils.h>

namespace maple {
namespace {
wxTextCtrl* Field(wxWindow* parent, wxFlexGridSizer* grid, const wxString& label, const std::string& value, long style = 0) {
    grid->Add(new wxStaticText(parent, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
    auto* control = new wxTextCtrl(parent, wxID_ANY, wxString::FromUTF8(value), wxDefaultPosition, wxDefaultSize, style);
    grid->Add(control, 1, wxEXPAND);
    return control;
}
std::string Text(wxTextCtrl* control) { return control->GetValue().ToStdString(wxConvUTF8); }
}
QuickCommandDialog::QuickCommandDialog(wxWindow* parent, QuickCommand initial)
    : wxDialog(parent, wxID_ANY, initial.id.empty() ? wxS("添加快捷命令") : wxS("编辑快捷命令"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), result_(std::move(initial)) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* grid = new wxFlexGridSizer(2, 8, 12); grid->AddGrowableCol(1);
    name_ = Field(this, grid, wxS("按钮名称"), result_.name);
    layout->Add(grid, 0, wxEXPAND | wxALL, 12);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("命令内容（支持多行）")), 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    command_ = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(result_.command), wxDefaultPosition, FromDIP(wxSize(520, 180)), wxTE_MULTILINE | wxTE_DONTWRAP | wxTE_RICH2);
    layout->Add(command_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("点击快捷按钮会直接向当前会话发送全部命令。快捷命令在所有会话共享，并随手动备份恢复。")), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 12);
    SetSizerAndFit(layout); SetMinSize(FromDIP(wxSize(600, 360)));
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        try {
            auto updated = result_; if (updated.id.empty()) updated.id = RandomId();
            auto name = name_->GetValue(); name.Trim(true).Trim(false);
            updated.name = name.ToStdString(wxConvUTF8); updated.command = Text(command_);
            ValidateQuickCommands({updated}); result_ = std::move(updated); EndModal(wxID_OK);
        } catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("快捷命令无效"), wxOK | wxICON_WARNING, this); }
    }, wxID_OK);
}
CredentialDialog::CredentialDialog(wxWindow* parent, Credential initial)
    : wxDialog(parent, wxID_ANY, initial.id.empty() ? wxS("新增凭据") : wxS("编辑凭据"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), result_(std::move(initial)) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("同一份凭据可供多台主机选择；修改后在下次连接或重连时生效。")), 0, wxALL, 16);
    auto* grid = new wxFlexGridSizer(2, 8, 12); grid->AddGrowableCol(1);
    name_ = Field(this, grid, wxS("凭据名称"), result_.name);
    username_ = Field(this, grid, wxS("用户名"), result_.username);
    grid->Add(new wxStaticText(this, wxID_ANY, wxS("认证方式")), 0, wxALIGN_CENTER_VERTICAL);
    auth_ = new wxChoice(this, wxID_ANY); auth_->Append(wxS("密码")); auth_->Append(wxS("私钥"));
    auth_->SetSelection(result_.auth == AuthMethod::Password ? 0 : 1); grid->Add(auth_, 1, wxEXPAND);
    password_ = Field(this, grid, wxS("SSH 密码"), result_.password, wxTE_PASSWORD);
    passphrase_ = Field(this, grid, wxS("私钥口令"), result_.passphrase, wxTE_PASSWORD);
    layout->Add(grid, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
    auto* key_header = new wxBoxSizer(wxHORIZONTAL);
    key_header->Add(new wxStaticText(this, wxID_ANY, wxS("私钥内容（存入本机配置，不依赖外部文件路径）")), 1, wxALIGN_CENTER_VERTICAL);
    auto* import = new wxButton(this, wxID_ANY, wxS("导入私钥…")); key_header->Add(import);
    layout->Add(key_header, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
    private_key_ = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(result_.private_key), wxDefaultPosition, wxSize(560, 130), wxTE_MULTILINE | wxTE_DONTWRAP);
    private_key_->SetFont(wxFont(wxFontInfo(9).Family(wxFONTFAMILY_TELETYPE)));
    layout->Add(private_key_, 1, wxEXPAND | wxALL, 16);
    layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
    SetSizerAndFit(layout); SetMinSize(wxSize(640, 480));
    const auto toggle = [this] { password_->Enable(auth_->GetSelection() == 0); passphrase_->Enable(auth_->GetSelection() == 1); private_key_->Enable(auth_->GetSelection() == 1); };
    toggle(); auth_->Bind(wxEVT_CHOICE, [toggle](wxCommandEvent&) { toggle(); });
    import->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog file(this, wxS("导入 SSH 私钥"), wxEmptyString, wxEmptyString, wxS("所有文件 (*.*)|*.*"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (file.ShowModal() != wxID_OK) return;
        try {
            const auto bytes = ReadBytes(std::filesystem::path(file.GetPath().ToStdWstring()));
            if (bytes.size() > 1024 * 1024) throw std::runtime_error("私钥超过 1 MiB");
            const auto text = wxString::FromUTF8(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            if (text.empty()) throw std::runtime_error("仅支持文本格式的 SSH 私钥");
            private_key_->SetValue(text); auth_->SetSelection(1); password_->Disable(); passphrase_->Enable(); private_key_->Enable();
        } catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("导入失败"), wxOK | wxICON_ERROR, this); }
    });
    Bind(wxEVT_BUTTON, &CredentialDialog::Accept, this, wxID_OK);
}
void CredentialDialog::Accept(wxCommandEvent&) {
    try {
        auto updated = result_; if (updated.id.empty()) updated.id = RandomId();
        updated.name = Text(name_); updated.username = Text(username_);
        updated.auth = auth_->GetSelection() == 0 ? AuthMethod::Password : AuthMethod::PrivateKey;
        updated.password = updated.auth == AuthMethod::Password ? Text(password_) : "";
        updated.private_key = updated.auth == AuthMethod::PrivateKey ? Text(private_key_) : "";
        updated.passphrase = updated.auth == AuthMethod::PrivateKey ? Text(passphrase_) : "";
        ValidateCredentials({updated}); result_ = std::move(updated); EndModal(wxID_OK);
    } catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("凭据无效"), wxOK | wxICON_WARNING, this); }
}
CredentialManagerDialog::CredentialManagerDialog(wxWindow* parent, Vault initial)
    : wxDialog(parent, wxID_ANY, wxS("凭据管理"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), vault_(std::move(initial)) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("凭据独立于主机保存，可被多台主机复用。正在使用的凭据不能删除。")), 0, wxALL, 16);
    list_ = new wxListBox(this, wxID_ANY, wxDefaultPosition, wxSize(550, 230));
    layout->Add(list_, 1, wxEXPAND | wxLEFT | wxRIGHT, 16);
    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    auto* create = new wxButton(this, wxID_ANY, wxS("新增凭据…")); auto* edit = new wxButton(this, wxID_ANY, wxS("编辑…")); auto* remove = new wxButton(this, wxID_ANY, wxS("删除"));
    actions->Add(create, 0, wxRIGHT, 8); actions->Add(edit, 0, wxRIGHT, 8); actions->Add(remove);
    layout->Add(actions, 0, wxALL, 16); layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
    SetSizerAndFit(layout); SetMinSize(wxSize(620, 400)); RefreshList();
    create->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Edit(true); }); edit->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Edit(false); });
    list_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) { Edit(false); });
    remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto selection = list_->GetSelection(); if (selection == wxNOT_FOUND) return;
        try {
            const auto& credential = vault_.credentials.at(selection);
            auto updated = vault_; RemoveCredential(updated, credential.id);
            if (wxMessageBox(wxS("删除凭据“") + wxString::FromUTF8(credential.name) + wxS("”？"), wxS("删除凭据"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
            vault_ = std::move(updated); RefreshList();
        } catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("无法删除"), wxOK | wxICON_WARNING, this); }
    });
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        try { ValidateCatalog(vault_); EndModal(wxID_OK); }
        catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("凭据无效"), wxOK | wxICON_WARNING, this); }
    }, wxID_OK);
}
void CredentialManagerDialog::RefreshList(const std::string& selected) {
    list_->Clear();
    for (const auto& credential : vault_.credentials) {
        const auto count = std::count_if(vault_.sessions.begin(), vault_.sessions.end(), [&](const auto& session) { return session.credential_id == credential.id; });
        list_->Append(wxString::FromUTF8(credential.name + " · " + credential.username) + wxString::Format(wxS("  （%zu 台主机）"), static_cast<std::size_t>(count)));
        if (credential.id == selected) list_->SetSelection(static_cast<int>(list_->GetCount()) - 1);
    }
    if (list_->GetSelection() == wxNOT_FOUND && list_->GetCount()) list_->SetSelection(0);
}
void CredentialManagerDialog::Edit(bool create) {
    const auto selection = list_->GetSelection(); if (!create && selection == wxNOT_FOUND) return;
    CredentialDialog dialog(this, create ? Credential{} : vault_.credentials.at(selection)); if (dialog.ShowModal() != wxID_OK) return;
    const auto credential = dialog.Result();
    if (create) vault_.credentials.push_back(credential); else vault_.credentials.at(selection) = credential;
    RefreshList(credential.id);
}
SessionDialog::SessionDialog(wxWindow* parent, Session initial, Vault vault, const wxString& title_override)
    : wxDialog(parent, wxID_ANY, !title_override.empty() ? title_override : wxString(initial.id.empty() ? wxS("新增会话") : wxS("编辑会话")), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      result_(std::move(initial)), vault_(std::move(vault)) {
    auto* layout = new wxBoxSizer(wxVERTICAL);

    auto* common_grid = new wxFlexGridSizer(2, 8, 12);
    common_grid->AddGrowableCol(1);
    common_grid->Add(new wxStaticText(this, wxID_ANY, wxS("连接类型")), 0, wxALIGN_CENTER_VERTICAL);
    protocol_ = new wxChoice(this, wxID_ANY);
    protocol_->Append(wxS("SSH 远程主机"));
    protocol_->Append(wxS("串口调试 (Serial / COM)"));
    protocol_->SetSelection(result_.protocol == SessionProtocol::Serial ? 1 : 0);
    common_grid->Add(protocol_, 1, wxEXPAND);

    name_ = Field(this, common_grid, wxS("会话名称"), result_.name);
    common_grid->Add(new wxStaticText(this, wxID_ANY, wxS("分组")), 0, wxALIGN_CENTER_VERTICAL);
    wxArrayString groups;
    for (const auto& session : vault_.sessions) {
        const auto group = wxString::FromUTF8(session.group);
        if (!group.empty() && groups.Index(group) == wxNOT_FOUND) groups.Add(group);
    }
    groups.Sort();
    group_ = new wxComboBox(this, wxID_ANY, wxString::FromUTF8(result_.group), wxDefaultPosition, wxDefaultSize, groups, wxCB_DROPDOWN);
    group_->SetHint(wxS("选择已有分组或输入新名称，留空为未分组"));
    common_grid->Add(group_, 1, wxEXPAND);
    layout->Add(common_grid, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);

    // SSH fields panel
    ssh_panel_ = new wxPanel(this);
    auto* ssh_grid = new wxFlexGridSizer(2, 8, 12);
    ssh_grid->AddGrowableCol(1);
    host_ = Field(ssh_panel_, ssh_grid, wxS("IP / 域名"), result_.host);
    ssh_grid->Add(new wxStaticText(ssh_panel_, wxID_ANY, wxS("端口")), 0, wxALIGN_CENTER_VERTICAL);
    port_ = new wxSpinCtrl(ssh_panel_, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1, 65535, result_.port);
    ssh_grid->Add(port_, 1, wxEXPAND);
    ssh_grid->Add(new wxStaticText(ssh_panel_, wxID_ANY, wxS("登录凭据")), 0, wxALIGN_CENTER_VERTICAL);
    auto* credentials = new wxBoxSizer(wxHORIZONTAL);
    credential_ = new wxChoice(ssh_panel_, wxID_ANY);
    credentials->Add(credential_, 1, wxEXPAND | wxRIGHT, 8);
    auto* manage = new wxButton(ssh_panel_, wxID_ANY, wxS("管理凭据…"));
    credentials->Add(manage);
    ssh_grid->Add(credentials, 1, wxEXPAND);
    ssh_grid->Add(new wxStaticText(ssh_panel_, wxID_ANY, wxS("连接超时（秒）")), 0, wxALIGN_CENTER_VERTICAL);
    timeout_ = new wxSpinCtrl(ssh_panel_, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1, 300, result_.timeout_seconds);
    ssh_grid->Add(timeout_, 1, wxEXPAND);
    ssh_panel_->SetSizer(ssh_grid);
    layout->Add(ssh_panel_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);

    // Serial fields panel
    serial_panel_ = new wxPanel(this);
    auto* ser_grid = new wxFlexGridSizer(2, 8, 12);
    ser_grid->AddGrowableCol(1);
    ser_grid->Add(new wxStaticText(serial_panel_, wxID_ANY, wxS("串口号 (COM)")), 0, wxALIGN_CENTER_VERTICAL);
    auto* port_row = new wxBoxSizer(wxHORIZONTAL);
    serial_port_ = new wxComboBox(serial_panel_, wxID_ANY, wxString::FromUTF8(result_.serial_port), wxDefaultPosition, wxDefaultSize, {}, wxCB_DROPDOWN);
    serial_port_->SetHint(wxS("选择已检测串口或直接输入（如 COM20）"));
    port_row->Add(serial_port_, 1, wxEXPAND | wxRIGHT, 8);
    auto* scan_btn = new wxButton(serial_panel_, wxID_ANY, wxS("扫描串口"));
    scan_btn->SetBitmap(theme::IconBundle(theme::UiIcon::Refresh, 14));
    port_row->Add(scan_btn, 0);
    ser_grid->Add(port_row, 1, wxEXPAND);

    ser_grid->Add(new wxStaticText(serial_panel_, wxID_ANY, wxS("波特率")), 0, wxALIGN_CENTER_VERTICAL);
    wxArrayString bauds;
    for (const char* b : {"110", "300", "600", "1200", "2400", "4800", "9600", "14400", "19200", "38400", "57600", "115200", "230400", "460800", "921600", "1500000", "2000000"}) {
        bauds.Add(b);
    }
    baud_rate_ = new wxComboBox(serial_panel_, wxID_ANY, wxString::Format("%u", result_.baud_rate), wxDefaultPosition, wxDefaultSize, bauds, wxCB_DROPDOWN);
    ser_grid->Add(baud_rate_, 1, wxEXPAND);

    ser_grid->Add(new wxStaticText(serial_panel_, wxID_ANY, wxS("数据位 / 校验 / 停止位")), 0, wxALIGN_CENTER_VERTICAL);
    auto* frame_row = new wxBoxSizer(wxHORIZONTAL);
    data_bits_ = new wxChoice(serial_panel_, wxID_ANY);
    for (const char* db : {"8", "7", "6", "5"}) data_bits_->Append(db);
    data_bits_->SetSelection(result_.data_bits == 7 ? 1 : result_.data_bits == 6 ? 2 : result_.data_bits == 5 ? 3 : 0);

    parity_ = new wxChoice(serial_panel_, wxID_ANY);
    parity_->Append(wxS("无校验 (N)"));
    parity_->Append(wxS("奇校验 (O)"));
    parity_->Append(wxS("偶校验 (E)"));
    parity_->Append(wxS("标记 (M)"));
    parity_->Append(wxS("空格 (S)"));
    parity_->SetSelection(result_.parity == "odd" ? 1 : result_.parity == "even" ? 2 : result_.parity == "mark" ? 3 : result_.parity == "space" ? 4 : 0);

    stop_bits_ = new wxChoice(serial_panel_, wxID_ANY);
    stop_bits_->Append("1");
    stop_bits_->Append("1.5");
    stop_bits_->Append("2");
    stop_bits_->SetSelection(result_.stop_bits == "1.5" ? 1 : result_.stop_bits == "2" ? 2 : 0);

    frame_row->Add(data_bits_, 1, wxRIGHT, 6);
    frame_row->Add(parity_, 2, wxRIGHT, 6);
    frame_row->Add(stop_bits_, 1);
    ser_grid->Add(frame_row, 1, wxEXPAND);

    ser_grid->Add(new wxStaticText(serial_panel_, wxID_ANY, wxS("流量控制")), 0, wxALIGN_CENTER_VERTICAL);
    flow_control_ = new wxChoice(serial_panel_, wxID_ANY);
    flow_control_->Append(wxS("无 (None)"));
    flow_control_->Append(wxS("RTS/CTS (硬件流控)"));
    flow_control_->Append(wxS("DTR/DSR (硬件流控)"));
    flow_control_->Append(wxS("XON/XOFF (软件流控)"));
    flow_control_->SetSelection(result_.flow_control == "rtscts" ? 1 : result_.flow_control == "dtrdsr" ? 2 : result_.flow_control == "xonxoff" ? 3 : 0);
    ser_grid->Add(flow_control_, 1, wxEXPAND);

    ser_grid->Add(new wxStaticText(serial_panel_, wxID_ANY, wxS("自动登录")), 0, wxALIGN_CENTER_VERTICAL);
    serial_auto_login_ = new wxCheckBox(serial_panel_, wxID_ANY, wxS("检测到 login: / Password: 时自动输入用户名和密码"));
    serial_auto_login_->SetValue(result_.serial_auto_login);
    ser_grid->Add(serial_auto_login_, 1, wxALIGN_CENTER_VERTICAL);

    serial_username_ = Field(serial_panel_, ser_grid, wxS("登录用户名"), result_.serial_username);
    serial_username_->SetHint(wxS("例如 root"));
    serial_password_ = Field(serial_panel_, ser_grid, wxS("登录密码"), result_.serial_password, wxTE_PASSWORD);
    serial_password_->SetHint(wxS("可留空（无密码开发板）"));

    auto sync_serial_login = [this] {
        const bool en = serial_auto_login_->GetValue();
        serial_username_->Enable(en);
        serial_password_->Enable(en);
    };
    sync_serial_login();
    serial_auto_login_->Bind(wxEVT_CHECKBOX, [sync_serial_login](wxCommandEvent&) { sync_serial_login(); });

    serial_panel_->SetSizer(ser_grid);
    layout->Add(serial_panel_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);

    hint_ = new wxStaticText(this, wxID_ANY, wxEmptyString);
    hint_->SetForegroundColour(theme::TextSecondary());
    layout->Add(hint_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
    layout->AddStretchSpacer();
    layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 16);

    SetSizerAndFit(layout);
    SetMinSize(FromDIP(wxSize(640, 390)));
    RefreshCredentials(result_.credential_id);
    RefreshSerialPorts(result_.serial_port);
    UpdateProtocolLayout();

    protocol_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { UpdateProtocolLayout(); });
    scan_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        RefreshSerialPorts(ExtractSerialPortName(serial_port_->GetValue().ToStdString(wxConvUTF8)));
    });
    manage->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto selected = credential_->GetSelection();
        const auto previous = selected == wxNOT_FOUND ? std::string{} : vault_.credentials.at(selected).id;
        CredentialManagerDialog dialog(this, vault_); if (dialog.ShowModal() != wxID_OK) return;
        vault_ = dialog.Result(); RefreshCredentials(previous);
    });
    Bind(wxEVT_BUTTON, &SessionDialog::Accept, this, wxID_OK);
}

void SessionDialog::RefreshCredentials(const std::string& selected) {
    credential_->Clear();
    for (const auto& credential : vault_.credentials) {
        credential_->Append(wxString::FromUTF8(credential.name + " · " + credential.username) + (credential.auth == AuthMethod::Password ? wxS("（密码）") : wxS("（私钥）")));
        if (credential.id == selected) credential_->SetSelection(static_cast<int>(credential_->GetCount()) - 1);
    }
    if (credential_->GetSelection() == wxNOT_FOUND && credential_->GetCount()) credential_->SetSelection(0);
}

void SessionDialog::RefreshSerialPorts(const std::string& preferred) {
    serial_port_->Clear();
    const auto ports = EnumerateSerialPorts();
    int match_idx = wxNOT_FOUND;
    for (std::size_t i = 0; i < ports.size(); ++i) {
        serial_port_->Append(wxString::FromUTF8(ports[i].DisplayLabel()));
        if (!preferred.empty() && _stricmp(ports[i].port_name.c_str(), preferred.c_str()) == 0) {
            match_idx = static_cast<int>(i);
        }
    }
    if (match_idx != wxNOT_FOUND) {
        serial_port_->SetSelection(match_idx);
    } else if (!preferred.empty()) {
        serial_port_->SetValue(wxString::FromUTF8(preferred));
    } else if (!ports.empty()) {
        serial_port_->SetSelection(0);
    }
}

void SessionDialog::UpdateProtocolLayout() {
    const bool is_serial = (protocol_->GetSelection() == 1);
    ssh_panel_->Show(!is_serial);
    serial_panel_->Show(is_serial);
    hint_->SetLabel(is_serial
        ? wxS("串口会话直接连接本机 COM 端口（支持 COM10+、1500000 等高速波特率及 HEX / 时间戳 / DTR / RTS / Break 调试），无需登录凭据。")
        : wxS("选择已有凭据即可复用用户名、密码或私钥，无需为每台主机重复填写。"));
    Layout();
    Fit();
}

void SessionDialog::Accept(wxCommandEvent&) {
    try {
        auto updated = result_;
        if (updated.id.empty()) updated.id = RandomId();
        updated.name = Text(name_);
        updated.group = group_->GetValue().ToStdString(wxConvUTF8);
        if (protocol_->GetSelection() == 1) {
            updated.protocol = SessionProtocol::Serial;
            updated.serial_port = ExtractSerialPortName(serial_port_->GetValue().ToStdString(wxConvUTF8));
            if (updated.name.empty() && !updated.serial_port.empty()) {
                updated.name = updated.serial_port;
            }
            unsigned long baud = 0;
            if (!baud_rate_->GetValue().Trim(true).Trim(false).ToULong(&baud) || baud < 110 || baud > 4000000) {
                throw std::runtime_error("请输入有效的串口波特率（110–4000000，例如 115200 或 1500000）");
            }
            updated.baud_rate = static_cast<std::uint32_t>(baud);
            constexpr std::uint8_t db_table[4] = {8, 7, 6, 5};
            updated.data_bits = db_table[std::clamp(data_bits_->GetSelection(), 0, 3)];
            constexpr const char* par_table[5] = {"none", "odd", "even", "mark", "space"};
            updated.parity = par_table[std::clamp(parity_->GetSelection(), 0, 4)];
            constexpr const char* stop_table[3] = {"1", "1.5", "2"};
            updated.stop_bits = stop_table[std::clamp(stop_bits_->GetSelection(), 0, 2)];
            constexpr const char* flow_table[4] = {"none", "rtscts", "dtrdsr", "xonxoff"};
            updated.flow_control = flow_table[std::clamp(flow_control_->GetSelection(), 0, 3)];
            updated.serial_auto_login = serial_auto_login_->GetValue();
            updated.serial_username = Text(serial_username_);
            updated.serial_password = Text(serial_password_);
            updated.host.clear();
            updated.credential_id.clear();
            ValidateSessions({updated});
        } else {
            updated.protocol = SessionProtocol::Ssh;
            updated.host = Text(host_);
            updated.port = static_cast<std::uint16_t>(port_->GetValue());
            updated.timeout_seconds = timeout_->GetValue();
            const auto selected = credential_->GetSelection();
            if (selected == wxNOT_FOUND) throw std::runtime_error("请先在“管理凭据”中新增凭据，再选择登录凭据");
            updated.credential_id = vault_.credentials.at(selected).id;
            ValidateSessions({updated});
            FindCredential(vault_, updated.credential_id);
        }
        result_ = std::move(updated);
        EndModal(wxID_OK);
    } catch (const std::exception& error) {
        wxMessageBox(wxString::FromUTF8(error.what()), wxS("会话参数无效"), wxOK | wxICON_WARNING, this);
    }
}
WebDavDialog::WebDavDialog(wxWindow* parent, WebDavSettings initial)
    : wxDialog(parent, wxID_ANY, wxS("WebDAV 手动备份设置"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), result_(std::move(initial)), test_timer_(this) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("填写 MapleStore 的 HTTPS WebDAV 地址，例如 https://nas.example/dav/。\n这些连接设置仅保存在本机，不包含在备份中。")), 0, wxALL, 16);
    auto* grid = new wxFlexGridSizer(2, 10, 12); grid->AddGrowableCol(1);
    url_ = Field(this, grid, wxS("WebDAV 地址"), result_.url);
    username_ = Field(this, grid, wxS("账号"), result_.username);
    password_ = Field(this, grid, wxS("密码"), result_.password, wxTE_PASSWORD);
    directory_ = Field(this, grid, wxS("备份子目录"), result_.directory);
    grid->Add(new wxStaticText(this, wxID_ANY, wxS("最多保留份数")), 0, wxALIGN_CENTER_VERTICAL);
    auto* retention_row = new wxBoxSizer(wxHORIZONTAL);
    max_backups_ = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(96, -1)),
        wxSP_ARROW_KEYS, 1, MaxBackupLimit, std::clamp(result_.max_backups, 1, MaxBackupLimit));
    retention_row->Add(max_backups_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    auto* retention_hint = new wxStaticText(this, wxID_ANY, wxS("份（1–100，每次备份校验后自动删除更旧文件）"));
    retention_hint->SetForegroundColour(theme::TextSecondary());
    retention_row->Add(retention_hint, 1, wxALIGN_CENTER_VERTICAL);
    grid->Add(retention_row, 1, wxEXPAND);
    layout->Add(grid, 1, wxEXPAND | wxLEFT | wxRIGHT, 16);
    auto* testing = new wxBoxSizer(wxHORIZONTAL);
    test_ = new wxButton(this, wxID_ANY, wxS("测试登录"));
    testing->Add(test_, 0, wxRIGHT, 12);
    test_status_ = new wxStaticText(this, wxID_ANY, wxS("验证登录和 WebDAV 目录访问，不会上传文件。"), wxDefaultPosition, wxSize(450, 56));
    test_status_->Wrap(450);
    testing->Add(test_status_, 1, wxALIGN_CENTER_VERTICAL);
    layout->Add(testing, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
    layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 16);
    SetSizerAndFit(layout); SetMinSize(wxSize(650, -1));
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        try {
            if (test_result_.valid()) return;
            result_ = ReadSettings(); EndModal(wxID_OK);
        } catch (const std::exception& error) { wxMessageBox(wxString::FromUTF8(error.what()), wxS("设置无效"), wxOK | wxICON_WARNING, this); }
    }, wxID_OK);
    test_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { TestLogin(); });
    for (auto* field : {url_, username_, password_, directory_}) {
        field->Bind(wxEVT_TEXT, [this](wxCommandEvent& event) {
            if (!test_result_.valid()) { test_status_->SetLabel(wxS("设置已修改，请点击“测试登录”重新验证。")); test_status_->Wrap(450); Layout(); }
            event.Skip();
        });
    }
    Bind(wxEVT_TIMER, &WebDavDialog::PollTest, this, test_timer_.GetId());
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { CancelTest(); }, wxID_CANCEL);
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
        if (test_result_.valid() && event.CanVeto()) { CancelTest(); event.Veto(); }
        else event.Skip();
    });
}
WebDavDialog::~WebDavDialog() {
    test_timer_.Stop();
    if (test_client_) test_client_->Cancel();
    if (test_result_.valid()) test_result_.wait();
}
WebDavSettings WebDavDialog::ReadSettings() const {
    auto settings = WebDavSettings{Text(url_), Text(username_), Text(password_), Text(directory_),
        std::clamp(max_backups_->GetValue(), 1, MaxBackupLimit)};
    ParseEndpoint(settings);
    if (settings.username.empty() || settings.password.empty()) throw std::runtime_error("请输入 WebDAV 账号和密码");
    return settings;
}
void WebDavDialog::TestLogin() {
    if (test_result_.valid()) return;
    try {
        auto client = std::make_shared<WebDavClient>(ReadSettings());
        test_result_ = std::async(std::launch::async, [client] {
            try { client->TestLogin(); return std::string{}; }
            catch (const std::exception& error) { return std::string(error.what()); }
        });
        test_client_ = std::move(client);
        closing_ = false;
        for (auto* field : {url_, username_, password_, directory_}) field->Disable();
        max_backups_->Disable();
        FindWindow(wxID_OK)->Disable(); test_->Disable(); test_->SetLabel(wxS("正在测试…"));
        test_status_->SetLabel(wxS("正在验证账号及 WebDAV 目录访问…"));
        test_timer_.Start(80);
    } catch (const std::exception& error) {
        test_status_->SetLabel(wxString::FromUTF8(error.what())); test_status_->Wrap(450); Layout();
    }
}
void WebDavDialog::PollTest(wxTimerEvent&) {
    if (!test_result_.valid() || test_result_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    const auto error = test_result_.get();
    test_timer_.Stop(); test_client_.reset();
    if (closing_) { EndModal(wxID_CANCEL); return; }
    for (auto* field : {url_, username_, password_, directory_}) field->Enable();
    max_backups_->Enable();
    FindWindow(wxID_OK)->Enable(); test_->Enable(); test_->SetLabel(wxS("测试登录"));
    test_status_->SetLabel(error.empty() ? wxString(wxS("登录成功，WebDAV 目录可访问。\n未上传文件；备份写入权限将在实际备份时验证。")) : wxS("测试失败：") + wxString::FromUTF8(error));
    test_status_->Wrap(450); Layout();
}
void WebDavDialog::CancelTest() {
    if (!test_result_.valid()) { EndModal(wxID_CANCEL); return; }
    closing_ = true; test_client_->Cancel();
    test_status_->SetLabel(wxS("正在取消测试，请稍候…"));
}

BackupManagerDialog::BackupManagerDialog(wxWindow* parent, WebDavSettings settings, std::vector<std::string> names,
    std::optional<std::int64_t> local_modified_unix, int local_schema_version)
    : wxDialog(parent, wxID_ANY, wxS("管理云端备份与恢复"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      settings_(std::move(settings)), names_(std::move(names)),
      local_modified_unix_(local_modified_unix), local_schema_version_(local_schema_version), timer_(this) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    summary_ = new wxStaticText(this, wxID_ANY, wxEmptyString);
    layout->Add(summary_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);

    list_ = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(520, 250)));
    layout->Add(list_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    status_ = new wxStaticText(this, wxID_ANY, wxS("双击或点击“恢复所选备份”可恢复；也可直接删除不需要的旧备份。"));
    status_->SetForegroundColour(theme::TextSecondary());
    layout->Add(status_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    delete_btn_ = new wxButton(this, wxID_ANY, wxS("删除所选备份"));
    prune_btn_ = new wxButton(this, wxID_ANY, wxS("清理超额旧备份"));
    restore_btn_ = new wxButton(this, wxID_OK, wxS("恢复所选备份"));
    close_btn_ = new wxButton(this, wxID_CANCEL, wxS("关闭"));
    actions->Add(delete_btn_, 0, wxRIGHT, 8);
    actions->Add(prune_btn_, 0, wxRIGHT, 8);
    actions->AddStretchSpacer();
    actions->Add(restore_btn_, 0, wxRIGHT, 8);
    actions->Add(close_btn_, 0);
    layout->Add(actions, 0, wxEXPAND | wxALL, 16);

    SetSizerAndFit(layout);
    SetMinSize(FromDIP(wxSize(580, 400)));
    RefreshList(0);

    list_->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { UpdateButtons(); });
    list_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) {
        if (pending_.valid()) return;
        const int sel = list_->GetSelection();
        if (sel != wxNOT_FOUND && static_cast<std::size_t>(sel) < names_.size()) {
            selected_ = names_.at(static_cast<std::size_t>(sel));
            EndModal(wxID_OK);
        }
    });
    restore_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (pending_.valid()) return;
        const int sel = list_->GetSelection();
        if (sel == wxNOT_FOUND || static_cast<std::size_t>(sel) >= names_.size()) return;
        selected_ = names_.at(static_cast<std::size_t>(sel));
        EndModal(wxID_OK);
    });
    delete_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (pending_.valid()) return;
        const int sel = list_->GetSelection();
        if (sel == wxNOT_FOUND || static_cast<std::size_t>(sel) >= names_.size()) return;
        const auto name = names_.at(static_cast<std::size_t>(sel));
        const auto label = list_->GetString(static_cast<unsigned int>(sel));
        const auto msg = wxString::Format(wxS("永久删除云端备份“%s”？\n文件：%s\n删除后无法撤销。"),
            label, wxString::FromUTF8(name));
        if (wxMessageBox(msg, wxS("删除旧备份"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
        StartDelete({name}, wxS("正在删除所选备份…"));
    });
    prune_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (pending_.valid()) return;
        const auto targets = SelectBackupsToPrune(names_, settings_.max_backups);
        if (targets.empty()) return;
        const auto msg = wxString::Format(wxS("将保留最新的 %d 份备份，并永久删除更旧的 %zu 份云端备份。\n确认清理？"),
            std::clamp(settings_.max_backups, 1, MaxBackupLimit), targets.size());
        if (wxMessageBox(msg, wxS("清理超额旧备份"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
        StartDelete(targets, wxString::Format(wxS("正在清理 %zu 份超额旧备份…"), targets.size()));
    });
    close_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { CancelOrClose(); });
    Bind(wxEVT_TIMER, &BackupManagerDialog::PollDelete, this, timer_.GetId());
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
        if (pending_.valid() && event.CanVeto()) { CancelOrClose(); event.Veto(); }
        else event.Skip();
    });
}
BackupManagerDialog::~BackupManagerDialog() {
    timer_.Stop();
    if (client_) client_->Cancel();
    if (pending_.valid()) pending_.wait();
}
void BackupManagerDialog::RefreshList(int prefer_index) {
    list_->Clear();
    const auto labels = BackupLabels(names_);
    for (const auto& label : labels) list_->Append(wxString::FromUTF8(label));
    if (!names_.empty()) {
        const int idx = std::clamp(prefer_index, 0, static_cast<int>(names_.size()) - 1);
        list_->SetSelection(idx);
    }
    const int limit = std::clamp(settings_.max_backups, 1, MaxBackupLimit);
    const std::string local_time = local_modified_unix_ ? FormatUnixSecondsLocal(*local_modified_unix_) : std::string{};
    const wxString local_meta = local_time.empty()
        ? wxString::Format(wxS("本地配置：格式 v%d · 尚未保存"), local_schema_version_)
        : wxString::Format(wxS("本地配置：格式 v%d · 最后修改 %s"), local_schema_version_, wxString::FromUTF8(local_time));
    summary_->SetLabel(wxString::Format(wxS("云端共 %zu 份备份（本机时间，最新在前；保留上限：%d 份）\n%s"),
        names_.size(), limit, local_meta));
    UpdateButtons();
}
void BackupManagerDialog::UpdateButtons() {
    const bool busy = pending_.valid();
    const bool has_sel = list_->GetSelection() != wxNOT_FOUND && !names_.empty();
    const int limit = std::clamp(settings_.max_backups, 1, MaxBackupLimit);
    list_->Enable(!busy);
    restore_btn_->Enable(!busy && has_sel);
    delete_btn_->Enable(!busy && has_sel);
    prune_btn_->Enable(!busy && static_cast<int>(names_.size()) > limit);
    close_btn_->SetLabel(busy ? wxS("取消删除") : wxS("关闭"));
}
void BackupManagerDialog::StartDelete(std::vector<std::string> targets, const wxString& progress_text) {
    try {
        auto client = std::make_shared<WebDavClient>(settings_);
        pending_ = std::async(std::launch::async, [client, targets = std::move(targets)]() mutable {
            DeleteOutcome outcome;
            for (const auto& name : targets) {
                try {
                    client->Delete(name);
                    outcome.deleted.push_back(name);
                } catch (const std::exception& error) {
                    if (outcome.error.empty()) outcome.error = error.what();
                    break;
                }
            }
            return outcome;
        });
        client_ = std::move(client);
        closing_ = false;
        status_->SetLabel(progress_text);
        UpdateButtons();
        timer_.Start(80);
    } catch (const std::exception& error) {
        status_->SetLabel(wxS("操作失败：") + wxString::FromUTF8(error.what()));
    }
}
void BackupManagerDialog::PollDelete(wxTimerEvent&) {
    if (!pending_.valid() || pending_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    const auto outcome = pending_.get();
    timer_.Stop();
    client_.reset();
    if (closing_) { EndModal(wxID_CANCEL); return; }
    const int previous_sel = list_->GetSelection();
    if (!outcome.deleted.empty()) {
        std::erase_if(names_, [&](const std::string& item) {
            return std::find(outcome.deleted.begin(), outcome.deleted.end(), item) != outcome.deleted.end();
        });
    }
    RefreshList(previous_sel == wxNOT_FOUND ? 0 : previous_sel);
    if (!outcome.error.empty()) {
        status_->SetLabel(wxString::Format(wxS("已删除 %zu 份，部分操作未完成：%s"),
            outcome.deleted.size(), wxString::FromUTF8(outcome.error)));
    } else {
        status_->SetLabel(wxString::Format(wxS("已成功删除 %zu 份旧备份。"), outcome.deleted.size()));
    }
}
void BackupManagerDialog::CancelOrClose() {
    if (!pending_.valid()) { EndModal(wxID_CANCEL); return; }
    closing_ = true;
    client_->Cancel();
    status_->SetLabel(wxS("正在取消删除，请稍候…"));
}

RestoreConfirmDialog::RestoreConfirmDialog(wxWindow* parent, const std::string& backup_name, const Vault& local, const Vault& backup,
    std::optional<std::int64_t> local_modified_unix)
    : wxDialog(parent, wxID_ANY, wxS("确认恢复 — 本地与备份差异对比"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
    const auto diff = CompareVaultsForRestore(local, backup);
    const auto labels = BackupLabels({backup_name});
    const auto backup_time_str = labels.empty() ? backup_name : labels.front();
    const auto backup_unix = BackupTimestampUnixSeconds(backup_name);
    const std::string local_time_str = local_modified_unix ? FormatUnixSecondsLocal(*local_modified_unix) : std::string{};

    auto* layout = new wxBoxSizer(wxVERTICAL);

    auto* meta_panel = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_SIMPLE);
    meta_panel->SetBackgroundColour(wxColour(248, 250, 252));
    auto* meta_sizer = new wxBoxSizer(wxVERTICAL);

    auto* local_row = new wxStaticText(meta_panel, wxID_ANY,
        wxString::Format(wxS("当前本地：配置格式 v%d · 程序 v%s · 最后修改 %s（%zu 会话 / %zu 凭据 / %zu 快捷命令）"),
            local.schema_version,
            wxString::FromUTF8(AppVersion()),
            local_time_str.empty() ? wxString(wxS("尚未保存")) : wxString::FromUTF8(local_time_str),
            local.sessions.size(), local.credentials.size(), local.quick_commands.size()));
    auto* remote_row = new wxStaticText(meta_panel, wxID_ANY,
        wxString::Format(wxS("云端备份：配置格式 v%d · 备份时间 %s（%zu 会话 / %zu 凭据 / %zu 快捷命令）"),
            backup.schema_version,
            wxString::FromUTF8(backup_time_str),
            backup.sessions.size(), backup.credentials.size(), backup.quick_commands.size()));
    wxFont bold_font = local_row->GetFont();
    bold_font.MakeBold();
    remote_row->SetFont(bold_font);
    meta_sizer->Add(local_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 10);
    meta_sizer->Add(remote_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 6);

    if (local_modified_unix && backup_unix) {
        const auto delta = *backup_unix - *local_modified_unix;
        wxString time_cmp;
        wxColour cmp_color = theme::TextSecondary();
        if (delta < -1) {
            time_cmp = wxString::Format(wxS("时间对比：该云端备份比当前本地更旧（早了 %s），确认恢复将回退本地数据！"),
                wxString::FromUTF8(FormatRelativeTimeDelta(-delta)));
            cmp_color = wxColour(0xB9, 0x1C, 0x1C);
        } else if (delta > 1) {
            time_cmp = wxString::Format(wxS("时间对比：该云端备份比当前本地更新（新了 %s）。"),
                wxString::FromUTF8(FormatRelativeTimeDelta(delta)));
            cmp_color = wxColour(0x04, 0x78, 0x57);
        } else {
            time_cmp = wxS("时间对比：云端备份时间与本地修改时间一致。");
        }
        auto* cmp_row = new wxStaticText(meta_panel, wxID_ANY, time_cmp);
        cmp_row->SetForegroundColour(cmp_color);
        meta_sizer->Add(cmp_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, 10);
    } else {
        auto* file_row = new wxStaticText(meta_panel, wxID_ANY, wxS("备份文件：") + wxString::FromUTF8(backup_name));
        file_row->SetForegroundColour(theme::TextSecondary());
        meta_sizer->Add(file_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, 10);
    }
    meta_panel->SetSizer(meta_sizer);
    layout->Add(meta_panel, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);

    const std::size_t total_removed = diff.sessions.removed.size() + diff.credentials.removed.size() + diff.quick_commands.removed.size();
    const std::size_t total_added = diff.sessions.added.size() + diff.credentials.added.size() + diff.quick_commands.added.size();
    const std::size_t total_modified = diff.sessions.modified.size() + diff.credentials.modified.size() + diff.quick_commands.modified.size();

    wxString summary_text;
    wxColour summary_color = theme::TextPrimary();
    if (!diff.HasChanges()) {
        summary_text = wxS("内容对比：该备份与当前本地数据完全一致，无需覆盖（恢复不会改变任何会话、凭据或快捷命令）。");
        summary_color = wxColour(0x04, 0x78, 0x57);
    } else if (total_removed > 0) {
        summary_text = wxString::Format(
            wxS("注意：本次恢复将移除本地的 %zu 项数据（会话 -%zu、凭据 -%zu、快捷命令 -%zu），同时新增 +%zu 项、覆盖 ~%zu 项。请核对下方明细，防止误操作！"),
            total_removed, diff.sessions.removed.size(), diff.credentials.removed.size(), diff.quick_commands.removed.size(),
            total_added, total_modified);
        summary_color = wxColour(0xB9, 0x1C, 0x1C);
    } else {
        summary_text = wxString::Format(
            wxS("变更摘要：将新增 +%zu 项、覆盖修改 ~%zu 项，不会移除任何本地现有条目。请核对下方明细后确认。"),
            total_added, total_modified);
        summary_color = wxColour(0xB4, 0x53, 0x09);
    }
    auto* summary = new wxStaticText(this, wxID_ANY, summary_text);
    summary->SetForegroundColour(summary_color);
    summary->Wrap(FromDIP(620));
    layout->Add(summary, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    auto* report = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(FormatRestoreDiffReport(diff, 30)),
        wxDefaultPosition, FromDIP(wxSize(640, 250)), wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP | wxHSCROLL);
    report->SetFont(wxFont(wxFontInfo(9).FaceName("Microsoft YaHei UI")));
    layout->Add(report, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    auto* note = new wxStaticText(this, wxID_ANY,
        wxS("安全说明：确认恢复前会自动保存一份本机备份副本（config/vault.before-restore.*.json）。\n本机主机指纹、WebDAV 设置、MCP 监听地址以及已打开的连接均保持不变；上方对比不展示任何明文密码或私钥。"));
    note->SetForegroundColour(theme::TextSecondary());
    note->Wrap(FromDIP(620));
    layout->Add(note, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->AddStretchSpacer();
    auto* confirm_btn = new wxButton(this, wxID_OK, diff.HasChanges() ? wxS("确认覆盖恢复") : wxS("仍然恢复"));
    auto* cancel_btn = new wxButton(this, wxID_CANCEL, wxS("取消"));
    cancel_btn->SetDefault();
    buttons->Add(confirm_btn, 0, wxRIGHT, 8);
    buttons->Add(cancel_btn, 0);
    layout->Add(buttons, 0, wxEXPAND | wxALL, 16);

    SetSizerAndFit(layout);
    SetMinSize(FromDIP(wxSize(680, 490)));
    cancel_btn->SetFocus();
}

McpSettingsDialog::McpSettingsDialog(wxWindow* parent, McpSettings initial, bool running)
    : wxDialog(parent, wxID_ANY, wxS("MCP 服务设置"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      result_(std::move(initial)), running_(running) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* intro = new wxStaticText(this, wxID_ANY,
        wxS("设置内置 MCP Streamable HTTP 服务的监听 IP 与端口（仅保存在本机 config/vault.json，不上传到云端备份）。"));
    intro->Wrap(520);
    layout->Add(intro, 0, wxEXPAND | wxALL, 16);

    auto* grid = new wxFlexGridSizer(2, 10, 12);
    grid->AddGrowableCol(1);

    grid->Add(new wxStaticText(this, wxID_ANY, wxS("监听 IP")), 0, wxALIGN_CENTER_VERTICAL);
    wxArrayString candidates;
    for (const auto& ip : LocalMcpBindAddresses()) candidates.Add(wxString::FromUTF8(ip));
    const auto initial_host = wxString::FromUTF8(result_.host.empty() ? std::string(DefaultMcpHost) : result_.host);
    if (candidates.Index(initial_host) == wxNOT_FOUND) candidates.Insert(initial_host, 0);
    host_ = new wxComboBox(this, wxID_ANY, initial_host, wxDefaultPosition, wxDefaultSize, candidates, wxCB_DROPDOWN);
    host_->SetHint(wxS("例如 127.0.0.1（本机）、0.0.0.0（所有网卡）或 ::1"));
    grid->Add(host_, 1, wxEXPAND);

    grid->Add(new wxStaticText(this, wxID_ANY, wxS("监听端口")), 0, wxALIGN_CENTER_VERTICAL);
    auto* port_row = new wxBoxSizer(wxHORIZONTAL);
    const int initial_port = result_.port == 0 ? static_cast<int>(DefaultMcpPort) : static_cast<int>(result_.port);
    port_ = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(110, -1)),
        wxSP_ARROW_KEYS, 1, 65535, initial_port);
    port_row->Add(port_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    auto* reset_btn = new wxButton(this, wxID_ANY, wxS("恢复默认 (127.0.0.1:18542)"));
    port_row->Add(reset_btn, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(port_row, 1, wxEXPAND);

    grid->Add(new wxStaticText(this, wxID_ANY, wxS("端点地址")), 0, wxALIGN_CENTER_VERTICAL);
    auto* ep_row = new wxBoxSizer(wxHORIZONTAL);
    endpoint_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    ep_row->Add(endpoint_, 1, wxEXPAND | wxRIGHT, 8);
    auto* copy_btn = new wxButton(this, wxID_ANY, wxS("复制地址"));
    ep_row->Add(copy_btn, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(ep_row, 1, wxEXPAND);

    layout->Add(grid, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);

    notice_ = new wxStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(520, 48)));
    layout->Add(notice_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
    layout->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 16);

    SetSizerAndFit(layout);
    SetMinSize(FromDIP(wxSize(580, -1)));
    UpdatePreview();

    host_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { UpdatePreview(); });
    host_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) { UpdatePreview(); });
    port_->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { UpdatePreview(); });
    port_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { UpdatePreview(); });
    reset_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        host_->SetValue(wxString::FromUTF8(DefaultMcpHost));
        port_->SetValue(DefaultMcpPort);
        UpdatePreview();
    });
    copy_btn->Bind(wxEVT_BUTTON, [this, copy_btn](wxCommandEvent&) {
        const auto value = endpoint_->GetValue();
        if (value.empty()) return;
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(value));
            wxTheClipboard->Close();
            copy_btn->SetLabel(wxS("已复制"));
        }
    });
    Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        try {
            McpSettings updated;
            updated.host = NormalizeMcpHost(host_->GetValue().ToStdString(wxConvUTF8));
            const int port_val = port_->GetValue();
            if (port_val < 1 || port_val > 65535) throw std::runtime_error("MCP 监听端口须为 1–65535");
            updated.port = static_cast<std::uint16_t>(port_val);
            ValidateMcpSettings(updated);
            result_ = std::move(updated);
            EndModal(wxID_OK);
        } catch (const std::exception& error) {
            wxMessageBox(wxString::FromUTF8(error.what()), wxS("MCP 设置无效"), wxOK | wxICON_WARNING, this);
        }
    }, wxID_OK);
}

void McpSettingsDialog::UpdatePreview() {
    const auto raw_host = host_->GetValue().ToStdString(wxConvUTF8);
    const int port_val = std::clamp(port_->GetValue(), 1, 65535);
    try {
        const auto normalized = NormalizeMcpHost(raw_host);
        endpoint_->SetValue(wxString::FromUTF8(FormatMcpEndpoint(normalized, static_cast<std::uint16_t>(port_val))));
        const bool loopback = IsLoopbackMcpHost(normalized);
        wxString text;
        if (loopback) {
            notice_->SetForegroundColour(theme::TextSecondary());
            text = wxS("当前为本机回环地址，仅允许本机进程访问。");
        } else {
            notice_->SetForegroundColour(wxColour(0xB4, 0x53, 0x09));
            text = wxS("注意：非回环地址会允许局域网内其他设备访问 MCP 端点（当前接口无访问令牌），请确认网络环境可信。");
        }
        if (running_) {
            text += wxS("\nMCP 服务正在运行，保存修改后将立即按新地址重启监听。");
        }
        notice_->SetLabel(text);
    } catch (const std::exception& error) {
        endpoint_->SetValue(wxEmptyString);
        notice_->SetForegroundColour(wxColour(0xB9, 0x1C, 0x1C));
        notice_->SetLabel(wxString::FromUTF8(error.what()));
    }
    notice_->Wrap(FromDIP(520));
    Layout();
}

UpdateDialog::UpdateDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, wxS("检查 GitHub 更新"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      timer_(this) {
    SetBackgroundColour(theme::SurfaceBg());
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* header = new wxStaticText(this, wxID_ANY,
        wxString::Format(wxS("当前版本：v%s    ·    发布源：github.com/%s"),
            wxString::FromUTF8(AppVersion()), wxString::FromUTF8(GitHubRepository())));
    header->SetForegroundColour(theme::TextSecondary());
    root->Add(header, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(16));

    status_label_ = new wxStaticText(this, wxID_ANY, wxS("正在连接 GitHub 检查最新版本…"));
    status_label_->SetFont(wxFont(wxFontInfo(10).FaceName("Microsoft YaHei UI").Bold()));
    status_label_->SetForegroundColour(theme::AccentBlue());
    root->Add(status_label_, 0, wxEXPAND | wxALL, FromDIP(16));

    notes_box_ = new wxTextCtrl(this, wxID_ANY, wxS("正在读取版本发布说明…"), wxDefaultPosition, FromDIP(wxSize(560, 200)),
        wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2);
    notes_box_->SetBackgroundColour(theme::SurfaceAltBg());
    root->Add(notes_box_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(16));

    gauge_ = new wxGauge(this, wxID_ANY, 100, wxDefaultPosition, FromDIP(wxSize(-1, 18)));
    root->Add(gauge_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(14));

    progress_label_ = new wxStaticText(this, wxID_ANY, wxS("升级过程将自动核验官方 SHA-256 校验文件与 Windows x64 PE 签名，保留本机 config/ 配置。"));
    progress_label_->SetForegroundColour(theme::TextSecondary());
    root->Add(progress_label_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(6));

    auto* btn_row = new wxBoxSizer(wxHORIZONTAL);
    check_btn_ = new wxButton(this, wxID_ANY, wxS("重新检查"));
    browser_btn_ = new wxButton(this, wxID_ANY, wxS("打开 GitHub Release 页面"));
    upgrade_btn_ = new wxButton(this, wxID_ANY, wxS("立即下载并原位升级"));
    cancel_btn_ = new wxButton(this, wxID_CANCEL, wxS("关闭"));

    btn_row->Add(check_btn_, 0, wxRIGHT, FromDIP(8));
    btn_row->Add(browser_btn_, 0, wxRIGHT, FromDIP(8));
    btn_row->AddStretchSpacer();
    btn_row->Add(upgrade_btn_, 0, wxRIGHT, FromDIP(8));
    btn_row->Add(cancel_btn_, 0);
    root->Add(btn_row, 0, wxEXPAND | wxALL, FromDIP(16));

    SetSizerAndFit(root);
    SetMinSize(FromDIP(wxSize(620, 420)));
    CentreOnParent();

    upgrade_btn_->Disable();
    check_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { StartCheck(); });
    upgrade_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { StartDownload(); });
    browser_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const std::string url = !release_.html_url.empty() && IsTrustedGitHubUrl(release_.html_url)
            ? release_.html_url
            : ("https://github.com/" + GitHubRepository() + "/releases");
        wxLaunchDefaultBrowser(wxString::FromUTF8(url));
    });
    cancel_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { RequestClose(); });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
        if (mode_ != Mode::Idle && ev.CanVeto()) {
            RequestClose();
            ev.Veto();
        } else {
            ev.Skip();
        }
    });
    Bind(wxEVT_TIMER, &UpdateDialog::OnTimer, this, timer_.GetId());

    StartCheck();
}

UpdateDialog::~UpdateDialog() {
    timer_.Stop();
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void UpdateDialog::StartCheck() {
    if (mode_ != Mode::Idle) return;
    if (worker_.joinable()) worker_.join();
    {
        const std::lock_guard lock(mutex_);
        mode_ = Mode::Checking;
        task_done_ = false;
        task_error_.clear();
        stage_text_ = "正在查询 GitHub Releases…";
        downloaded_bytes_ = 0;
        total_bytes_ = 0;
    }
    check_btn_->Disable();
    upgrade_btn_->Disable();
    cancel_btn_->SetLabel(wxS("取消"));
    gauge_->Pulse();
    status_label_->SetForegroundColour(theme::AccentBlue());
    status_label_->SetLabel(wxS("正在连接 GitHub 检查最新版本…"));
    progress_label_->SetLabel(wxS("正在查询仓库最新稳定版标签（maplessh-v*）…"));

    worker_ = std::jthread([this](std::stop_token stop) {
        try {
            auto info = CheckGitHubUpdate(stop, AppVersion());
            const std::lock_guard lock(mutex_);
            release_ = std::move(info);
        } catch (const std::exception& e) {
            const std::lock_guard lock(mutex_);
            task_error_ = e.what();
        }
        const std::lock_guard lock(mutex_);
        task_done_ = true;
    });
    timer_.Start(60);
}

void UpdateDialog::StartDownload() {
    if (mode_ != Mode::Idle || !release_.found || !release_.update_available) return;
    if (worker_.joinable()) worker_.join();
    const auto exe_path = ExecutablePath();
    const auto info = release_;
    {
        const std::lock_guard lock(mutex_);
        mode_ = Mode::Downloading;
        task_done_ = false;
        task_error_.clear();
        staged_path_.clear();
        downloaded_bytes_ = 0;
        total_bytes_ = info.exe_size;
        stage_text_ = "准备下载更新…";
    }
    check_btn_->Disable();
    upgrade_btn_->Disable();
    cancel_btn_->SetLabel(wxS("取消下载"));
    gauge_->SetValue(0);
    status_label_->SetForegroundColour(theme::AccentBlue());
    status_label_->SetLabel(wxString::Format(wxS("正在下载 MapleSSH v%s 并校验完整性…"), wxString::FromUTF8(info.latest_version)));

    worker_ = std::jthread([this, info, exe_path](std::stop_token stop) {
        try {
            auto staged = DownloadVerifiedUpdate(info, exe_path, stop,
                [this](std::uint64_t done, std::uint64_t total, std::string_view stage) {
                    const std::lock_guard lock(mutex_);
                    downloaded_bytes_ = done;
                    total_bytes_ = total;
                    stage_text_ = std::string(stage);
                });
            ReplaceExecutableAtomically(exe_path, staged);
            const std::lock_guard lock(mutex_);
            staged_path_ = std::move(staged);
        } catch (const std::exception& e) {
            const std::lock_guard lock(mutex_);
            task_error_ = e.what();
        }
        const std::lock_guard lock(mutex_);
        task_done_ = true;
    });
    timer_.Start(60);
}

void UpdateDialog::OnTimer(wxTimerEvent&) {
    bool done = false;
    Mode finished_mode = Mode::Idle;
    std::string err;
    std::string stage;
    std::uint64_t dl = 0, tot = 0;
    {
        const std::lock_guard lock(mutex_);
        done = task_done_;
        finished_mode = mode_;
        err = task_error_;
        stage = stage_text_;
        dl = downloaded_bytes_;
        tot = total_bytes_;
        if (done) mode_ = Mode::Idle;
    }

    if (!done) {
        if (finished_mode == Mode::Checking) {
            gauge_->Pulse();
        } else if (finished_mode == Mode::Downloading) {
            if (tot > 0) {
                gauge_->SetValue(static_cast<int>(std::clamp(100.0 * static_cast<double>(dl) / static_cast<double>(tot), 0.0, 100.0)));
                progress_label_->SetLabel(wxString::FromUTF8(stage) + wxString::Format("  (%s / %s)",
                    wxString::FromUTF8(FormatHumanBytes(dl)),
                    wxString::FromUTF8(FormatHumanBytes(tot))));
            } else {
                gauge_->Pulse();
                progress_label_->SetLabel(wxString::FromUTF8(stage) + wxString::Format("  (%s)",
                    wxString::FromUTF8(FormatHumanBytes(dl))));
            }
        }
        return;
    }

    timer_.Stop();
    if (worker_.joinable()) worker_.join();

    if (closing_) {
        EndModal(wxID_CANCEL);
        return;
    }

    check_btn_->Enable();
    cancel_btn_->SetLabel(wxS("关闭"));

    if (!err.empty()) {
        gauge_->SetValue(0);
        status_label_->SetForegroundColour(theme::AccentRed());
        status_label_->SetLabel(wxS("检查或升级未完成"));
        progress_label_->SetLabel(wxString::FromUTF8(err));
        upgrade_btn_->Enable(release_.found && release_.update_available);
        Layout();
        return;
    }

    if (finished_mode == Mode::Checking) {
        gauge_->SetValue(0);
        if (!release_.found) {
            status_label_->SetForegroundColour(theme::TextPrimary());
            status_label_->SetLabel(wxString::Format(wxS("GitHub 仓库暂无已发布的正式版 Release（当前 v%s）"), wxString::FromUTF8(AppVersion())));
            notes_box_->SetValue(wxS("尚未在 GitHub Releases 中检测到带有 MapleSSH.exe 与 MapleSSH.exe.sha256 附件的稳定版本标签（maplessh-v*）。\n推送代码到 main 分支或推送 maplessh-v* 标签后，GitHub Actions 会自动构建并发布。"));
            progress_label_->SetLabel(wxS("就绪"));
            upgrade_btn_->Disable();
        } else if (!release_.update_available) {
            status_label_->SetForegroundColour(theme::AccentGreen());
            status_label_->SetLabel(wxString::Format(wxS("当前已是最新版本（v%s）"), wxString::FromUTF8(AppVersion())));
            wxString details = wxString::Format(wxS("最新发布版本：%s (%s)\n发布时间：%s\n\n%s"),
                wxString::FromUTF8(release_.title.empty() ? ("MapleSSH " + release_.latest_version) : release_.title),
                wxString::FromUTF8(release_.tag_name),
                wxString::FromUTF8(release_.published_at.empty() ? "-" : release_.published_at),
                wxString::FromUTF8(release_.notes.empty() ? "（无详细更新说明）" : release_.notes));
            notes_box_->SetValue(details);
            progress_label_->SetLabel(wxS("无需升级"));
            upgrade_btn_->Disable();
        } else {
            status_label_->SetForegroundColour(theme::AccentBlue());
            status_label_->SetLabel(wxString::Format(wxS("发现新版本：v%s（当前 v%s，大小 %s）"),
                wxString::FromUTF8(release_.latest_version),
                wxString::FromUTF8(AppVersion()),
                wxString::FromUTF8(FormatHumanBytes(release_.exe_size))));
            wxString details = wxString::Format(wxS("版本：%s (%s)\n发布时间：%s\n\n%s"),
                wxString::FromUTF8(release_.title.empty() ? ("MapleSSH " + release_.latest_version) : release_.title),
                wxString::FromUTF8(release_.tag_name),
                wxString::FromUTF8(release_.published_at.empty() ? "-" : release_.published_at),
                wxString::FromUTF8(release_.notes.empty() ? "（无详细更新说明）" : release_.notes));
            notes_box_->SetValue(details);
            progress_label_->SetLabel(wxS("点击“立即下载并原位升级”将自动校验 SHA-256、替换当前 EXE 并重启。"));
            upgrade_btn_->Enable();
            upgrade_btn_->SetFocus();
        }
        Layout();
    } else if (finished_mode == Mode::Downloading) {
        gauge_->SetValue(100);
        upgraded_ = true;
        status_label_->SetForegroundColour(theme::AccentGreen());
        status_label_->SetLabel(wxString::Format(wxS("已成功升级至 v%s，校验通过！"), wxString::FromUTF8(release_.latest_version)));
        progress_label_->SetLabel(wxS("正在准备重启新版本程序…"));
        EndModal(wxID_OK);
    }
}

void UpdateDialog::RequestClose() {
    if (mode_ == Mode::Idle) {
        EndModal(wxID_CANCEL);
        return;
    }
    closing_ = true;
    worker_.request_stop();
    cancel_btn_->Disable();
    progress_label_->SetLabel(wxS("正在取消网络操作，请稍候…"));
}

}
