#include "main_frame.hpp"
#include "dialogs.hpp"
#include "backup_labels.hpp"
#include "command_input.hpp"
#include "file_paths.hpp"
#include "monitor_client.hpp"
#include "ui_theme.hpp"
#include "updater.hpp"
#include <wx/aboutdlg.h>
#include <wx/choicdlg.h>
#include <wx/dc.h>
#include <wx/filedlg.h>
#include <wx/imaglist.h>
#include <wx/textdlg.h>
#include <wx/wrapsizer.h>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>

namespace maple {
namespace {
enum {
    IdNew = wxID_HIGHEST + 1,
    IdNewSerial,
    IdEdit,
    IdDuplicate,
    IdDelete,
    IdConnect,
    IdDisconnect,
    IdReconnect,
    IdSettings,
    IdBackup,
    IdRestore,
    IdCancel,
    IdLicenses,
    IdCredentials,
    IdRenameGroup,
    IdToggleSidebar,
    IdToggleMcp,
    IdMcpSettings,
    IdToggleFiles,
    IdCheckUpdates
};

class SessionItem final : public wxTreeItemData {
public:
    explicit SessionItem(std::string value) : id(std::move(value)) {}
    std::string id;
};

class GroupItem final : public wxTreeItemData {
public:
    explicit GroupItem(std::string value) : name(std::move(value)) {}
    std::string name;
};

class CommandTextCtrl final : public wxTextCtrl {
public:
    explicit CommandTextCtrl(wxWindow* parent) {
        Create(parent, wxID_ANY, wxEmptyString, wxDefaultPosition, parent->FromDIP(wxSize(-1, 36)),
            wxTE_MULTILINE | wxTE_RICH2 | wxTE_NO_VSCROLL | wxBORDER_NONE);
    }
protected:
    WXDWORD MSWGetStyle(long style, WXDWORD* extended) const override {
        const auto native = wxTextCtrl::MSWGetStyle(style, extended);
        return (native & ~(WS_HSCROLL | WS_VSCROLL)) | ES_AUTOVSCROLL;
    }
};

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto lower = [](std::string_view s) {
        std::string r(s);
        std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return r;
    };
    return lower(haystack).find(lower(needle)) != std::string::npos;
}

std::string CurrentTimestampPrefix() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::string PrepareSerialTextPayload(std::string_view text, int line_ending_mode) {
    const char* eol = line_ending_mode == 0 ? "\r\n" : line_ending_mode == 1 ? "\n" : line_ending_mode == 2 ? "\r" : "";
    std::string out;
    out.reserve(text.size() + 4);
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out += (*eol ? eol : "\r\n");
        } else if (text[i] == '\n') {
            out += (*eol ? eol : "\n");
        } else {
            out.push_back(text[i]);
        }
    }
    if (*eol) out += eol;
    return out;
}
} // namespace

MainFrame::MainFrame(Storage storage, Vault vault, std::function<void(std::filesystem::path)> on_relaunch)
    : wxFrame(nullptr, wxID_ANY, wxString::FromUTF8("MapleSSH v" + AppVersion()), wxDefaultPosition, wxSize(1280, 820)),
      storage_(std::move(storage)), vault_(std::move(vault)),
      keys_(storage_.Directory() / "known_hosts"), on_relaunch_(std::move(on_relaunch)), timer_(this) {
    SetMinSize(wxSize(920, 580));
    SetIcons(wxIconBundle("IDI_APPICON", nullptr));
    SetBackgroundColour(theme::ChromeBg());

    auto* menus = new wxMenuBar;
    auto* sessions = new wxMenu;
    sessions->Append(IdNew, wxS("新增 SSH 会话\tCtrl+N"));
    sessions->Append(IdNewSerial, wxS("新增串口会话 (COM)…\tCtrl+Shift+S"));
    sessions->Append(IdEdit, wxS("编辑会话"));
    sessions->Append(IdDuplicate, wxS("复制会话…\tCtrl+D"));
    sessions->Append(IdDelete, wxS("删除会话"));
    sessions->AppendSeparator();
    sessions->Append(IdConnect, wxS("连接 / 打开\tCtrl+Enter"));
    sessions->Append(IdDisconnect, wxS("断开 / 关闭当前连接"));
    sessions->Append(IdReconnect, wxS("重新连接"));
    sessions->AppendSeparator();
    sessions->Append(IdCredentials, wxS("凭据管理…"));
    sessions->AppendSeparator();
    sessions->Append(wxID_EXIT, wxS("退出"));

    auto* backup = new wxMenu;
    backup->Append(IdSettings, wxS("WebDAV 设置…"));
    backup->AppendSeparator();
    backup->Append(IdBackup, wxS("手动备份…"));
    backup->Append(IdRestore, wxS("管理备份 / 恢复…"));
    backup->Append(IdCancel, wxS("取消当前操作"));

    auto* view = new wxMenu;
    view->AppendCheckItem(IdToggleSidebar, wxS("会话栏\tCtrl+Shift+L"));
    view->Check(IdToggleSidebar, true);
    view->AppendCheckItem(IdToggleFiles, wxS("底部工作区（文件 / 监控 / 快捷命令）\tCtrl+Shift+F"));
    view->Check(IdToggleFiles, true);
    view->AppendSeparator();
    view->AppendCheckItem(IdToggleMcp, wxS("MCP 服务\tCtrl+Shift+M"));
    view->Check(IdToggleMcp, false);
    view->Append(IdMcpSettings, wxS("MCP 服务设置…"));

    auto* help = new wxMenu;
    help->Append(IdCheckUpdates, wxS("检查 GitHub 更新…\tCtrl+Shift+U"));
    help->AppendSeparator();
    help->Append(wxID_ABOUT, wxS("关于 MapleSSH"));
    help->Append(IdLicenses, wxS("第三方许可证…"));

    menus->Append(sessions, wxS("会话"));
    menus->Append(backup, wxS("备份"));
    menus->Append(view, wxS("视图"));
    menus->Append(help, wxS("帮助"));
    SetMenuBar(menus);

    auto* toolbar = CreateToolBar(wxTB_FLAT | wxTB_TEXT | wxTB_HORZ_TEXT);
    toolbar->SetBackgroundColour(theme::SurfaceBg());
    toolbar->SetToolBitmapSize(toolbar->FromDIP(wxSize(16, 16)));
    toolbar->AddTool(IdNew, wxS("新增 SSH"), theme::IconBundle(theme::UiIcon::Plus, 16), wxS("新增 SSH 会话 (Ctrl+N)"));
    toolbar->AddTool(IdNewSerial, wxS("串口"), theme::IconBundle(theme::UiIcon::SerialIdle, 16), wxS("新增串口调试会话 (Ctrl+Shift+S)"));
    toolbar->AddTool(IdEdit, wxS("编辑"), theme::IconBundle(theme::UiIcon::Edit, 16), wxS("编辑选中会话"));
    toolbar->AddTool(IdConnect, wxS("连接"), theme::IconBundle(theme::UiIcon::Connect, 16), wxS("连接选中会话 (Ctrl+Enter)"));
    toolbar->AddTool(IdDisconnect, wxS("断开"), theme::IconBundle(theme::UiIcon::Disconnect, 16), wxS("断开当前终端或关闭串口"));
    toolbar->AddTool(IdReconnect, wxS("重连"), theme::IconBundle(theme::UiIcon::Reconnect, 16), wxS("重新连接当前终端或重新打开串口"));
    toolbar->AddTool(IdCredentials, wxS("凭据"), theme::IconBundle(theme::UiIcon::Key, 16), wxS("管理可复用的账号密码与私钥"));
    toolbar->AddSeparator();
    toolbar->AddTool(IdBackup, wxS("备份"), theme::IconBundle(theme::UiIcon::CloudUpload, 16), wxS("手动备份到 WebDAV"));
    toolbar->AddTool(IdRestore, wxS("恢复"), theme::IconBundle(theme::UiIcon::CloudDownload, 16), wxS("管理云端备份、删除旧备份或恢复配置"));
    toolbar->AddTool(IdSettings, wxS("WebDAV"), theme::IconBundle(theme::UiIcon::Settings, 16), wxS("WebDAV 连接设置"));
    toolbar->AddSeparator();
    toolbar->AddCheckTool(IdToggleSidebar, wxS("会话栏"), theme::IconBundle(theme::UiIcon::Sidebar, 16), wxBitmapBundle(), wxS("收起或展开左侧会话栏 (Ctrl+Shift+L)"));
    toolbar->AddCheckTool(IdToggleFiles, wxS("工作区"), theme::IconBundle(theme::UiIcon::BottomPane, 16), wxBitmapBundle(), wxS("收起或展开底部工作区 (Ctrl+Shift+F)"));
    toolbar->AddSeparator();
    toolbar->AddTool(IdCheckUpdates, wxS("检查更新"), theme::IconBundle(theme::UiIcon::Upgrade, 16), wxS("从 GitHub Releases 检查并原位升级新版本"));
    toolbar->Realize();
    toolbar->ToggleTool(IdToggleSidebar, true);
    toolbar->ToggleTool(IdToggleFiles, true);

    auto* splitter = new theme::FlatSplitterWindow(this, theme::ChromeBg(), theme::BorderColor());
    sidebar_splitter_ = splitter;

    // Left Session Sidebar with Search & Modern Tree Icons
    sidebar_panel_ = new wxPanel(splitter);
    sidebar_panel_->SetBackgroundColour(theme::SurfaceBg());
    auto* side_sizer = new wxBoxSizer(wxVERTICAL);

    auto* side_header = new wxPanel(sidebar_panel_);
    side_header->SetBackgroundColour(theme::HeaderBg());
    auto* sh_row = new wxBoxSizer(wxHORIZONTAL);
    auto* sh_title = new wxStaticText(side_header, wxID_ANY, wxS("主机与串口"));
    sh_title->SetFont(wxFont(wxFontInfo(9).FaceName("Microsoft YaHei UI").Bold()));
    sh_title->SetForegroundColour(theme::TextPrimary());
    sh_row->Add(sh_title, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
    auto* quick_add = new wxButton(side_header, wxID_ANY, wxS("+ 新增"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    quick_add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Edit(true, SessionProtocol::Ssh); });
    sh_row->Add(quick_add, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(4));
    side_header->SetSizer(sh_row);
    side_sizer->Add(side_header, 0, wxEXPAND);

    search_box_ = new wxTextCtrl(sidebar_panel_, wxID_ANY);
    search_box_->SetHint(wxS("搜索名称 / IP / COM / 分组…"));
    search_box_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
        search_filter_ = search_box_->GetValue().ToStdString(wxConvUTF8);
        BuildTree();
    });
    side_sizer->Add(search_box_, 0, wxEXPAND | wxALL, FromDIP(6));

    const int icon_px = FromDIP(16);
    auto* tree_icons = new wxImageList(icon_px, icon_px, true);
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::FolderYellow, icon_px)); // 0 group
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::ServerIdle, icon_px));   // 1 SSH idle
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::ServerOnline, icon_px)); // 2 SSH connected
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::SerialIdle, icon_px));   // 3 Serial idle
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::SerialOnline, icon_px)); // 4 Serial open

    tree_ = new wxTreeCtrl(sidebar_panel_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_HIDE_ROOT | wxTR_HAS_BUTTONS | wxTR_LINES_AT_ROOT | wxBORDER_NONE);
    tree_->SetBackgroundColour(theme::SurfaceBg());
    tree_->SetForegroundColour(theme::TextPrimary());
    tree_->AssignImageList(tree_icons);
    side_sizer->Add(tree_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));
    sidebar_panel_->SetSizer(side_sizer);

    notebook_ = new wxAuiNotebook(splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxAUI_NB_SCROLL_BUTTONS | wxAUI_NB_CLOSE_ON_ACTIVE_TAB | wxBORDER_NONE);
    notebook_->SetArtProvider(new theme::MapleTabArt(false));

    // Modern Start Page
    auto* welcome = new wxPanel(notebook_);
    welcome->SetBackgroundColour(theme::ChromeBg());
    auto* welcome_outer = new wxBoxSizer(wxVERTICAL);
    welcome_outer->AddStretchSpacer();

    auto* card = new wxPanel(welcome);
    card->SetBackgroundColour(theme::SurfaceBg());
    auto* card_layout = new wxBoxSizer(wxVERTICAL);

    auto* logo = new wxStaticBitmap(card, wxID_ANY, theme::IconBundle(theme::UiIcon::MapleLogo, 64));
    card_layout->Add(logo, 0, wxALIGN_CENTER | wxTOP, FromDIP(24));

    auto* title = new wxStaticText(card, wxID_ANY, wxString::FromUTF8("MapleSSH  v" + AppVersion()));
    title->SetFont(wxFont(wxFontInfo(24).FaceName("Microsoft YaHei UI").Bold()));
    title->SetForegroundColour(theme::TextPrimary());
    card_layout->Add(title, 0, wxALIGN_CENTER | wxTOP, FromDIP(10));

    auto* subtitle = new wxStaticText(card, wxID_ANY, wxS("轻量原生 Windows x64 SSH / 串口一体化运维调试工作台"));
    subtitle->SetFont(wxFont(wxFontInfo(11).FaceName("Microsoft YaHei UI")));
    subtitle->SetForegroundColour(theme::AccentBlue());
    card_layout->Add(subtitle, 0, wxALIGN_CENTER | wxTOP | wxBOTTOM, FromDIP(10));

    auto* description = new wxStaticText(card, wxID_ANY,
        wxS("• 多标签深色交互终端（支持 SSH 与本机 COM 串口调试，含 HEX 收发、时间戳、DTR/RTS/Break、定时发送与日志保存）\n"
            "• 双栏可视化 SFTP 文件管理器（远程目录树、递归目录/文件上传下载、列头排序与终端 cd 跳转）\n"
            "• 实时远程服务器监控（CPU / 内存 / 交换 / 网卡流量曲线 / 文件系统磁盘 / 可排序进程表 / Docker 容器）\n"
            "• 单文件绿色便携：配置保存在同目录 config/，支持 WebDAV 手动备份与 GitHub SHA-256 校验一键升级"));
    description->SetFont(wxFont(wxFontInfo(10).FaceName("Microsoft YaHei UI")));
    description->SetForegroundColour(theme::TextSecondary());
    card_layout->Add(description, 0, wxALIGN_CENTER | wxLEFT | wxRIGHT, FromDIP(36));

    auto* quick_btns = new wxBoxSizer(wxHORIZONTAL);
    auto add_start_btn = [&](const wxString& label, theme::UiIcon ic, int cmd_id) {
        auto* b = new wxButton(card, cmd_id, label);
        b->SetBitmap(theme::IconBundle(ic, 16));
        b->Bind(wxEVT_BUTTON, [this, cmd_id](wxCommandEvent&) {
            wxCommandEvent evt(wxEVT_MENU, cmd_id);
            ProcessWindowEvent(evt);
        });
        quick_btns->Add(b, 0, wxALL, FromDIP(6));
    };
    add_start_btn(wxS("新增 SSH 会话"), theme::UiIcon::Plus, IdNew);
    add_start_btn(wxS("新建串口调试"), theme::UiIcon::SerialIdle, IdNewSerial);
    add_start_btn(wxS("凭据管理"), theme::UiIcon::Key, IdCredentials);
    add_start_btn(wxS("检查 GitHub 更新"), theme::UiIcon::Upgrade, IdCheckUpdates);
    card_layout->Add(quick_btns, 0, wxALIGN_CENTER | wxTOP | wxBOTTOM, FromDIP(24));
    card->SetSizer(card_layout);

    welcome_outer->Add(card, 0, wxALIGN_CENTER | wxALL, FromDIP(24));
    welcome_outer->AddStretchSpacer();
    welcome->SetSizer(welcome_outer);
    notebook_->AddPage(welcome, wxS("开始"), true, theme::IconBundle(theme::UiIcon::MapleLogo, 16));

    sidebar_width_ = FromDIP(255);
    splitter->SetMinimumPaneSize(FromDIP(190));
    splitter->SetSashGravity(0.0);
    splitter->SplitVertically(sidebar_panel_, notebook_, sidebar_width_);

    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(splitter, 1, wxEXPAND);
    SetSizer(layout);

    CreateStatusBar(3);
    const int widths[]{-1, FromDIP(210), FromDIP(140)};
    SetStatusWidths(3, widths);
    SetStatusText(wxS("就绪 · 双击左侧主机或串口即可连接"), 0);
    SetStatusText(wxS("手动 WebDAV 备份"), 1);
    SetStatusText(wxString::FromUTF8("版本 v" + AppVersion()), 2);

    mcp_server_ = std::make_unique<McpServer>(McpServer::Callbacks{
        [this] { return McpListSessions(); },
        [this](std::string_view id) { return McpSessionStatus(id); },
        [this](std::string_view id, std::string_view text) { return McpSendInput(id, text); },
        [this](std::string_view id, std::size_t max_bytes) { return McpReadOutput(id, max_bytes); },
        [this](std::string_view id) { return McpDisconnect(id); },
        [this](std::string_view id) { return McpConnect(id); },
        [this](std::string_view tool, std::string_view arguments) { return McpFiles(tool, arguments); }
    });

    BuildTree();

    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        const auto module = GetModuleHandleW(nullptr);
        const auto resource = FindResourceW(module, L"THIRD_PARTY_NOTICES", RT_RCDATA);
        const auto loaded = resource ? LoadResource(module, resource) : nullptr;
        const auto* bytes = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
        if (!bytes) { wxMessageBox(wxS("无法读取内嵌许可证"), "MapleSSH", wxOK | wxICON_ERROR, this); return; }
        wxDialog dialog(this, wxID_ANY, wxS("第三方许可证"), wxDefaultPosition, wxSize(850, 650), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        auto* dlg_layout = new wxBoxSizer(wxVERTICAL);
        auto* text = new wxTextCtrl(&dialog, wxID_ANY, wxString::FromUTF8(bytes, SizeofResource(module, resource)), wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
        dlg_layout->Add(text, 1, wxEXPAND | wxALL, 10);
        dlg_layout->Add(dialog.CreateButtonSizer(wxOK), 0, wxEXPAND | wxALL, 10);
        dialog.SetSizer(dlg_layout);
        dialog.ShowModal();
    }, IdLicenses);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Edit(true, SessionProtocol::Ssh); }, IdNew);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Edit(true, SessionProtocol::Serial); }, IdNewSerial);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Edit(false); }, IdEdit);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Duplicate(); }, IdDuplicate);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Delete(); }, IdDelete);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ConnectSelected(); }, IdConnect);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (auto* tab = ActiveTab()) tab->StopConnection(); }, IdDisconnect);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (job_) return;
        if (auto* tab = ActiveTab()) {
            try {
                const auto current = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&](const auto& session) { return session.id == tab->session.id; });
                ConnectTab(*tab, current == vault_.sessions.end() ? tab->session : *current);
            } catch (const std::exception& error) { ShowError(error); }
        }
    }, IdReconnect);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ManageCredentials(); }, IdCredentials);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { RenameSelectedGroup(); }, IdRenameGroup);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ToggleSidebar(); }, IdToggleSidebar);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ToggleMcp(); }, IdToggleMcp);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ConfigureMcp(); }, IdMcpSettings);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { ToggleFiles(); }, IdToggleFiles);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { CheckForUpdates(); }, IdCheckUpdates);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Settings(); }, IdSettings);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Backup(); }, IdBackup);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Restore(); }, IdRestore);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (job_ && job_->client) job_->client->Cancel(); }, IdCancel);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { wxFrame::Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxMessageBox(wxString::FromUTF8("MapleSSH v" + AppVersion()) +
            wxS("\nwxWidgets · libssh2 · libvterm · OpenSSL · Win32 Serial\n\n单文件绿色 SSH 终端、串口调试器、SFTP 文件管理与服务器/Docker 实时监控工作台。\n支持 GitHub Releases SHA-256 校验一键升级。\n第三方许可证已内嵌在程序资源 THIRD_PARTY_NOTICES 中。"),
            wxS("关于 MapleSSH"), wxOK | wxICON_INFORMATION, this);
    }, wxID_ABOUT);

    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        if (event.GetId() == IdToggleSidebar) event.Check(sidebar_splitter_->IsSplit());
        else if (event.GetId() == IdToggleMcp) event.Check(mcp_enabled_);
        else if (event.GetId() == IdToggleFiles) event.Check(files_visible_);
        else if (event.GetId() == IdCancel) event.Enable(job_ && job_->client);
        else if ((event.GetId() >= IdNew && event.GetId() <= IdRestore) || event.GetId() == IdCredentials || event.GetId() == IdRenameGroup || event.GetId() == IdCheckUpdates || event.GetId() == IdMcpSettings) event.Enable(!job_);
    });

    tree_->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& ev) {
        if (dynamic_cast<SessionItem*>(tree_->GetItemData(ev.GetItem()))) ConnectSelected();
        else ev.Skip();
    });
    tree_->Bind(wxEVT_TREE_ITEM_MENU, &MainFrame::TreeMenu, this);

    notebook_->Bind(wxEVT_AUINOTEBOOK_PAGE_CLOSE, [this](wxAuiNotebookEvent& event) {
        auto* page = notebook_->GetPage(event.GetSelection());
        const auto found = std::find_if(tabs_.begin(), tabs_.end(), [page](const auto& tab) { return tab->page == page; });
        if (found == tabs_.end()) { event.Veto(); return; }
        (*found)->terminal->SetSender({});
        (*found)->terminal->SetResize({});
        (*found)->StopConnection();
        tabs_.erase(found);
        UpdateSessionIcons();
        event.Skip();
    });

    Bind(wxEVT_TIMER, &MainFrame::Poll, this);
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::Close, this);
    timer_.Start(35);
    Centre();
}

MainFrame::~MainFrame() {
    timer_.Stop();
    mcp_accepting_ = false;
    CancelMcpApprovals();
    if (mcp_server_) mcp_server_->Stop();
    if (job_ && job_->client) job_->client->Cancel();
    if (background_.joinable()) background_.join();
    for (auto& tab : tabs_) {
        tab->terminal->SetSender({});
        tab->terminal->SetResize({});
        tab->StopConnection();
    }
}

void MainFrame::ShowError(const std::exception& error) {
    wxMessageBox(wxString::FromUTF8(error.what()), "MapleSSH", wxOK | wxICON_ERROR, this);
}

void MainFrame::BuildTree() {
    const auto selected = SelectedId();
    session_tree_items_.clear();
    tree_->Freeze();
    tree_->DeleteAllItems();
    const auto root = tree_->AddRoot(wxS("会话"));
    std::map<std::string, wxTreeItemId> groups;

    for (const auto& session : vault_.sessions) {
        const auto addr = session.protocol == SessionProtocol::Serial
            ? (session.serial_port + " · " + std::to_string(session.baud_rate))
            : session.host;
        if (!search_filter_.empty() &&
            !ContainsCaseInsensitive(session.name, search_filter_) &&
            !ContainsCaseInsensitive(addr, search_filter_) &&
            !ContainsCaseInsensitive(session.group, search_filter_)) {
            continue;
        }
        const auto& group = session.group;
        if (!groups.contains(group)) {
            groups[group] = tree_->AppendItem(root, group.empty() ? wxString(wxS("未分组")) : wxString::FromUTF8(group), 0, 0, new GroupItem(group));
        }
        bool online = false;
        for (const auto& tab : tabs_) {
            if (tab->session.id == session.id && tab->IsConnected()) { online = true; break; }
        }
        const int img = session.protocol == SessionProtocol::Serial ? (online ? 4 : 3) : (online ? 2 : 1);
        const wxString label = wxString::FromUTF8(session.name + "  (" + addr + ")");
        const auto item = tree_->AppendItem(groups[group], label, img, img, new SessionItem(session.id));
        session_tree_items_[session.id] = item;
        if (session.id == selected) tree_->SelectItem(item);
    }
    tree_->ExpandAll();
    tree_->Thaw();
}

void MainFrame::UpdateSessionIcons() {
    for (const auto& [sid, item] : session_tree_items_) {
        if (!item.IsOk()) continue;
        const auto s_it = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&](const auto& s) { return s.id == sid; });
        const bool is_serial = s_it != vault_.sessions.end() && s_it->protocol == SessionProtocol::Serial;
        bool online = false;
        for (const auto& tab : tabs_) {
            if (tab->session.id == sid && tab->IsConnected()) { online = true; break; }
        }
        const int want = is_serial ? (online ? 4 : 3) : (online ? 2 : 1);
        if (tree_->GetItemImage(item) != want) {
            tree_->SetItemImage(item, want);
            tree_->SetItemImage(item, want, wxTreeItemIcon_Selected);
        }
    }
}

std::string MainFrame::SelectedId() const {
    const auto item = tree_->GetSelection();
    if (!item.IsOk()) return {};
    const auto* data = dynamic_cast<SessionItem*>(tree_->GetItemData(item));
    return data ? data->id : std::string{};
}

void MainFrame::Edit(bool create, SessionProtocol default_protocol) {
    if (job_) return;
    Session initial;
    if (create) {
        initial.protocol = default_protocol;
        const auto selected = tree_->GetSelection();
        if (selected.IsOk()) {
            if (const auto* group = dynamic_cast<GroupItem*>(tree_->GetItemData(selected))) initial.group = group->name;
            else if (const auto* sess = dynamic_cast<SessionItem*>(tree_->GetItemData(selected))) {
                const auto f = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&](const auto& s) { return s.id == sess->id; });
                if (f != vault_.sessions.end()) initial.group = f->group;
            }
        }
    } else {
        const auto id = SelectedId();
        const auto found = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&id](const auto& session) { return session.id == id; });
        if (found == vault_.sessions.end()) return;
        initial = *found;
    }
    SessionDialog dialog(this, initial, vault_);
    if (dialog.ShowModal() != wxID_OK) return;
    auto updated = dialog.ResultVault();
    const auto session = dialog.Result();
    if (create) updated.sessions.push_back(session);
    else for (auto& entry : updated.sessions) if (entry.id == session.id) entry = session;
    Save(std::move(updated));
}

void MainFrame::Duplicate() {
    if (job_) return;
    const auto id = SelectedId();
    const auto found = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&id](const auto& session) { return session.id == id; });
    if (found == vault_.sessions.end()) return;
    SessionDialog dialog(this, MakeSessionCopy(vault_, *found), vault_, wxS("复制会话"));
    if (dialog.ShowModal() != wxID_OK) return;
    auto updated = dialog.ResultVault();
    const auto session = dialog.Result();
    const auto pos = std::find_if(updated.sessions.begin(), updated.sessions.end(), [&id](const auto& entry) { return entry.id == id; });
    if (pos != updated.sessions.end()) updated.sessions.insert(std::next(pos), session);
    else updated.sessions.push_back(session);
    Save(std::move(updated));
}

void MainFrame::TreeMenu(wxTreeEvent& event) {
    if (job_ || !event.GetItem().IsOk()) return;
    tree_->SelectItem(event.GetItem());
    if (dynamic_cast<GroupItem*>(tree_->GetItemData(event.GetItem()))) {
        wxMenu menu;
        menu.Append(IdNew, wxS("在此分组新增 SSH 会话…"));
        menu.Append(IdNewSerial, wxS("在此分组新增串口会话…"));
        menu.AppendSeparator();
        menu.Append(IdRenameGroup, wxS("重命名分组…"));
        tree_->PopupMenu(&menu);
    } else if (dynamic_cast<SessionItem*>(tree_->GetItemData(event.GetItem()))) {
        wxMenu menu;
        menu.Append(IdConnect, wxS("连接 / 打开"));
        menu.AppendSeparator();
        menu.Append(IdEdit, wxS("编辑会话…"));
        menu.Append(IdDuplicate, wxS("复制会话…"));
        menu.Append(IdDelete, wxS("删除会话…"));
        tree_->PopupMenu(&menu);
    }
}

void MainFrame::RenameSelectedGroup() {
    if (job_) return;
    const auto selected = tree_->GetSelection();
    if (!selected.IsOk()) return;
    const auto* group = dynamic_cast<GroupItem*>(tree_->GetItemData(selected));
    if (!group) return;
    const auto previous = group->name;
    wxTextEntryDialog dialog(this, wxS("输入新的分组名称，该组中的会话会一起更新。"), wxS("重命名分组"), wxString::FromUTF8(previous));
    if (dialog.ShowModal() != wxID_OK) return;
    try {
        auto name = dialog.GetValue();
        name.Trim(true).Trim(false);
        if (name.ToStdString(wxConvUTF8) == previous) return;
        Save(RenameGroup(vault_, previous, name.ToStdString(wxConvUTF8)));
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::ManageCredentials() {
    if (job_) return;
    CredentialManagerDialog dialog(this, vault_);
    if (dialog.ShowModal() == wxID_OK) Save(dialog.Result());
}

void MainFrame::Delete() {
    if (job_) return;
    const auto id = SelectedId();
    if (id.empty()) return;
    if (wxMessageBox(wxS("删除所选会话？不会影响已经打开的连接。"), wxS("删除会话"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
    auto updated = vault_;
    std::erase_if(updated.sessions, [&id](const auto& session) { return session.id == id; });
    Save(std::move(updated));
}

void MainFrame::CheckForUpdates() {
    if (job_) return;
    UpdateDialog dialog(this);
    if (dialog.ShowModal() == wxID_OK && dialog.Upgraded()) {
        const wxString prompt = tabs_.empty()
            ? wxString::Format(wxS("MapleSSH v%s 已完成 SHA-256 校验与原位替换。\n是否立即重启程序以启用新版本？"), wxString::FromUTF8(dialog.UpgradedVersion()))
            : wxString::Format(wxS("MapleSSH v%s 已完成 SHA-256 校验与原位替换。\n立即重启将断开当前已打开的连接；选择“否”则下次启动时自动生效。\n是否立即重启？"), wxString::FromUTF8(dialog.UpgradedVersion()));
        if (wxMessageBox(prompt, wxS("升级完成"), wxYES_NO | wxYES_DEFAULT | wxICON_INFORMATION, this) == wxYES) {
            relaunching_for_update_ = true;
            if (on_relaunch_) on_relaunch_(ExecutablePath());
            wxFrame::Close(true);
        } else {
            SetStatusText(wxString::Format(wxS("已升级到 v%s，重启程序后生效"), wxString::FromUTF8(dialog.UpgradedVersion())), 0);
        }
    }
}

MainFrame::Tab* MainFrame::ActiveTab() {
    const auto selected = notebook_->GetSelection();
    if (selected == wxNOT_FOUND) return nullptr;
    auto* page = notebook_->GetPage(selected);
    for (auto& tab : tabs_) if (tab->page == page) return tab.get();
    return nullptr;
}

void MainFrame::ConnectSelected() {
    if (job_) return;
    try {
        const auto id = SelectedId();
        const auto found = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&id](const auto& session) { return session.id == id; });
        if (found == vault_.sessions.end()) return;
        if (tabs_.size() >= 16) throw std::runtime_error("最多同时打开 16 个终端标签");
        if (found->protocol == SessionProtocol::Ssh) FindCredential(vault_, found->credential_id);
        auto tab = std::make_unique<Tab>();
        tab->session = *found;
        auto page = std::make_unique<wxPanel>(notebook_);
        tab->page = page.get();
        BuildTabWorkbench(*tab);
        ConnectTab(*tab, *found);
        const auto init_icon = found->protocol == SessionProtocol::Serial ? theme::UiIcon::SerialIdle : theme::UiIcon::ServerIdle;
        notebook_->AddPage(tab->page, wxString::FromUTF8(found->name), true, theme::IconBundle(init_icon, 16));
        page.release();
        tabs_.push_back(std::move(tab));
        RefreshQuickCommands();
        tabs_.back()->terminal->SetFocus();
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::ConnectTab(Tab& tab, const Session& session) {
    tab.StopConnection();
    tab.session = session;
    tab.last_rx_shown = UINT64_MAX;
    tab.last_tx_shown = UINT64_MAX;
    tab.serial_at_line_start = true;
    auto* target = &tab;
    if (session.protocol == SessionProtocol::Serial) {
        tab.client.reset();
        tab.auto_login.Configure(session.serial_auto_login, session.serial_username, session.serial_password);
        if (tab.serial_auto_login_cb) {
            tab.serial_auto_login_cb->Enable(!session.serial_username.empty());
            tab.serial_auto_login_cb->SetValue(tab.auto_login.Enabled());
        }
        tab.serial_client = std::make_unique<SerialClient>(session);
        auto* serial = tab.serial_client.get();
        tab.terminal->SetSender([this, target, serial](std::string text) {
            try {
                if (serial->Send(text) && target->serial_local_echo) {
                    target->terminal->Feed(text);
                }
            } catch (const std::exception& error) { SetStatusText(wxString::FromUTF8(error.what())); }
        });
        tab.terminal->SetResize({});
        tab.serial_client->Start();
        tab.terminal->SetFocus();
    } else {
        tab.serial_client.reset();
        auto client = std::make_unique<SshClient>(session, FindCredential(vault_, session.credential_id));
        tab.client = std::move(client);
        auto* connection = tab.client.get();
        tab.terminal->SetSender([this, connection](std::string text) {
            try { connection->Send(std::move(text)); }
            catch (const std::exception& error) { SetStatusText(wxString::FromUTF8(error.what())); }
        });
        tab.terminal->SetResize([connection](int rows, int columns) { connection->Resize(rows, columns); });
        tab.client->Start(tab.terminal->Rows(), tab.terminal->Columns());
        tab.terminal->SetFocus();
    }
}

void MainFrame::ToggleSidebar() {
    if (sidebar_splitter_->IsSplit()) {
        sidebar_width_ = sidebar_splitter_->GetSashPosition();
        sidebar_splitter_->Unsplit(sidebar_panel_);
        if (auto* tab = ActiveTab()) tab->terminal->SetFocus();
        else notebook_->SetFocus();
    } else {
        sidebar_panel_->Show();
        sidebar_splitter_->SplitVertically(sidebar_panel_, notebook_, sidebar_width_);
    }
    const bool visible = sidebar_splitter_->IsSplit();
    GetMenuBar()->Check(IdToggleSidebar, visible);
    GetToolBar()->ToggleTool(IdToggleSidebar, visible);
    Layout();
}

void MainFrame::ToggleMcp() {
    try {
        if (mcp_enabled_) {
            mcp_accepting_ = false;
            CancelMcpApprovals();
            mcp_server_->Stop();
            mcp_enabled_ = false;
            SetStatusText(wxS("MCP 服务已关闭"), 0);
        } else {
            mcp_server_->Start(vault_.mcp.host, vault_.mcp.port);
            mcp_accepting_ = true;
            mcp_enabled_ = true;
            SetStatusText(wxString::FromUTF8("MCP 服务已开启：" + mcp_server_->EndpointUrl()), 0);
        }
        GetMenuBar()->Check(IdToggleMcp, mcp_enabled_);
    } catch (const std::exception& error) {
        mcp_accepting_ = false;
        mcp_enabled_ = false;
        GetMenuBar()->Check(IdToggleMcp, false);
        ShowError(error);
    }
}

void MainFrame::ConfigureMcp() {
    if (job_) return;
    McpSettingsDialog dialog(this, vault_.mcp, mcp_enabled_);
    if (dialog.ShowModal() != wxID_OK) return;
    const auto updated_mcp = dialog.Result();
    const bool changed = (updated_mcp.host != vault_.mcp.host || updated_mcp.port != vault_.mcp.port);
    if (!changed) return;
    auto updated = vault_;
    updated.mcp = updated_mcp;
    Save(std::move(updated));
    if (mcp_enabled_) {
        try {
            mcp_accepting_ = false;
            CancelMcpApprovals();
            mcp_server_->Stop();
            mcp_server_->Start(updated_mcp.host, updated_mcp.port);
            mcp_accepting_ = true;
            SetStatusText(wxString::FromUTF8("MCP 服务已重启：" + mcp_server_->EndpointUrl()), 0);
        } catch (const std::exception& error) {
            mcp_accepting_ = false;
            mcp_enabled_ = false;
            GetMenuBar()->Check(IdToggleMcp, false);
            SetStatusText(wxS("MCP 服务重启失败"), 0);
            ShowError(error);
        }
    } else {
        SetStatusText(wxString::FromUTF8("MCP 端点已保存：" + FormatMcpEndpoint(updated_mcp.host, updated_mcp.port)), 0);
    }
}

void MainFrame::ToggleFiles() {
    files_visible_ = !files_visible_;
    for (auto& tab : tabs_) {
        if (files_visible_) {
            tab->bottom_book->Show();
            tab->workbench_splitter->SplitHorizontally(tab->terminal_area, tab->bottom_book, -tab->bottom_height);
        } else {
            tab->bottom_height = std::max(FromDIP(140), tab->workbench_splitter->GetClientSize().y - tab->workbench_splitter->GetSashPosition());
            tab->workbench_splitter->Unsplit(tab->bottom_book);
        }
        tab->page->Layout();
    }
    GetMenuBar()->Check(IdToggleFiles, files_visible_);
    GetToolBar()->ToggleTool(IdToggleFiles, files_visible_);
    Layout();
}

std::string MainFrame::InvokeMcpUi(std::function<std::string()> work) {
    struct Request { std::promise<std::string> result; std::atomic<bool> cancelled{false}; };
    auto request = std::make_shared<Request>();
    auto future = request->result.get_future();
    CallAfter([this, weak = std::weak_ptr<Request>(request), work = std::move(work)]() mutable {
        auto pending = weak.lock();
        if (!pending || pending->cancelled || !mcp_accepting_) return;
        try { pending->result.set_value(work()); } catch (...) { pending->result.set_exception(std::current_exception()); }
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
        if (!mcp_accepting_ || std::chrono::steady_clock::now() >= deadline) {
            request->cancelled = true;
            throw std::runtime_error("MCP 服务已关闭或界面正忙，请检查状态后再决定是否重试");
        }
    }
    return future.get();
}

std::string MainFrame::McpListSessions() {
    return InvokeMcpUi([this] {
        nlohmann::json sessions = nlohmann::json::array();
        for (const auto& session : vault_.sessions) {
            bool open = false; bool connected = false;
            for (const auto& tab : tabs_) if (tab->session.id == session.id) { open = true; connected = tab->IsConnected(); break; }
            if (session.protocol == SessionProtocol::Serial) {
                sessions.push_back({{"id", session.id}, {"name", session.name}, {"group", session.group}, {"protocol", "serial"},
                    {"serial_port", session.serial_port}, {"baud_rate", session.baud_rate}, {"open", open}, {"connected", connected}});
            } else {
                sessions.push_back({{"id", session.id}, {"name", session.name}, {"group", session.group}, {"protocol", "ssh"},
                    {"host", session.host}, {"port", session.port}, {"open", open}, {"connected", connected}});
            }
        }
        return sessions.dump();
    });
}

std::string MainFrame::McpSessionStatus(std::string_view id) {
    return InvokeMcpUi([this, key = std::string(id)] {
        const auto found = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&key](const auto& session) { return session.id == key; });
        if (found == vault_.sessions.end()) throw std::runtime_error("找不到指定会话");
        nlohmann::json result = found->protocol == SessionProtocol::Serial
            ? nlohmann::json{{"id", found->id}, {"name", found->name}, {"protocol", "serial"}, {"serial_port", found->serial_port}, {"baud_rate", found->baud_rate}, {"open", false}, {"connected", false}}
            : nlohmann::json{{"id", found->id}, {"name", found->name}, {"protocol", "ssh"}, {"host", found->host}, {"port", found->port}, {"open", false}, {"connected", false}};
        for (const auto& tab : tabs_) if (tab->session.id == key) { result["open"] = true; result["connected"] = tab->IsConnected(); break; }
        return result.dump();
    });
}

std::string MainFrame::McpSendInput(std::string_view id, std::string_view text) {
    return InvokeMcpUi([this, key = std::string(id), input = std::string(text)] {
        for (const auto& tab : tabs_) if (tab->session.id == key) {
            if (!tab->SendBytes(input)) throw std::runtime_error("会话未连接，输入未发送");
            return nlohmann::json{{"accepted", true}, {"session_id", key}, {"bytes", input.size()}}.dump();
        }
        throw std::runtime_error("会话未打开，请先在 MapleSSH 中连接");
    });
}

std::string MainFrame::McpReadOutput(std::string_view id, std::size_t max_bytes) {
    return InvokeMcpUi([this, key = std::string(id), max_bytes] {
        for (const auto& tab : tabs_) if (tab->session.id == key) return nlohmann::json{{"session_id", key}, {"output", tab->OutputSnapshot(max_bytes)}}.dump();
        throw std::runtime_error("会话未打开");
    });
}

std::string MainFrame::McpDisconnect(std::string_view id) {
    return InvokeMcpUi([this, key = std::string(id)] {
        for (const auto& tab : tabs_) if (tab->session.id == key) { tab->StopConnection(); return nlohmann::json{{"disconnected", true}, {"session_id", key}}.dump(); }
        throw std::runtime_error("会话未打开");
    });
}

std::string MainFrame::McpConnect(std::string_view id) {
    return InvokeMcpUi([this, key = std::string(id)] {
        const auto found = std::find_if(vault_.sessions.begin(), vault_.sessions.end(), [&key](const auto& session) { return session.id == key; });
        if (found == vault_.sessions.end()) throw std::runtime_error("找不到指定会话");
        if (found->protocol == SessionProtocol::Ssh) FindCredential(vault_, found->credential_id);
        for (auto& tab : tabs_) if (tab->session.id == key) {
            ConnectTab(*tab, *found);
            notebook_->SetSelection(notebook_->GetPageIndex(tab->page));
            return nlohmann::json{{"started", true}, {"session_id", key}, {"reconnected", true}}.dump();
        }
        if (tabs_.size() >= 16) throw std::runtime_error("最多同时打开 16 个终端标签");
        auto tab = std::make_unique<Tab>();
        tab->session = *found;
        auto page = std::make_unique<wxPanel>(notebook_);
        tab->page = page.get();
        BuildTabWorkbench(*tab);
        ConnectTab(*tab, *found);
        const auto init_icon = found->protocol == SessionProtocol::Serial ? theme::UiIcon::SerialIdle : theme::UiIcon::ServerIdle;
        notebook_->AddPage(tab->page, wxString::FromUTF8(found->name), true, theme::IconBundle(init_icon, 16));
        page.release();
        tabs_.push_back(std::move(tab));
        RefreshQuickCommands();
        tabs_.back()->terminal->SetFocus();
        return nlohmann::json{{"started", true}, {"session_id", key}, {"reconnected", false}}.dump();
    });
}

void MainFrame::SaveSerialLog(Tab& tab) {
    const auto data = tab.OutputSnapshot(4 * 1024 * 1024);
    wxFileDialog dlg(this, wxS("保存串口日志"), {},
        wxString::FromUTF8(tab.session.serial_port + "_log.txt"),
        wxS("日志文件 (*.log;*.txt)|*.log;*.txt|所有文件 (*.*)|*.*"),
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    try {
        std::ofstream out(std::filesystem::path(dlg.GetPath().ToStdWstring()), std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("无法写入日志文件");
        if (!data.empty()) out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) throw std::runtime_error("写入日志文件不完整");
        SetStatusText(wxS("串口日志已保存：") + dlg.GetPath(), 0);
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::BuildTabWorkbench(Tab& tab) {
    auto* target = &tab;
    const bool is_serial = tab.IsSerial();

    tab.workbench_splitter = new theme::FlatSplitterWindow(tab.page, theme::ChromeBg(), theme::BorderColor());
    tab.workbench_splitter->SetMinimumPaneSize(FromDIP(110));
    tab.workbench_splitter->SetSashGravity(1.0);

    auto* cmd_splitter = new theme::FlatSplitterWindow(tab.workbench_splitter, theme::CmdBarBg(), theme::CmdBorder());
    cmd_splitter->SetMinimumPaneSize(FromDIP(is_serial ? 88 : 48));
    cmd_splitter->SetSashGravity(1.0);
    tab.terminal_area = cmd_splitter;

    tab.terminal = new TerminalPanel(cmd_splitter);

    auto* command_panel = new wxPanel(cmd_splitter);
    command_panel->SetBackgroundColour(theme::CmdBarBg());
    command_panel->SetForegroundColour(theme::TermFg());
    auto* cmd_pad = new wxBoxSizer(wxVERTICAL);

    // Serial Debug Control Strip (HEX display, timestamps, echo, DTR, RTS, Break, counters, clear, save log)
    if (is_serial) {
        auto* debug_row = new wxBoxSizer(wxHORIZONTAL);
        tab.serial_stats = new wxStaticText(command_panel, wxID_ANY,
            wxString::FromUTF8(FormatSerialSummary(tab.session) + "   |   RX: 0 B   TX: 0 B"));
        tab.serial_stats->SetForegroundColour(wxColour(148, 197, 253));
        debug_row->Add(tab.serial_stats, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));

        auto add_chk = [&](const wxString& label, bool initial, auto on_toggle) {
            auto* cb = new wxCheckBox(command_panel, wxID_ANY, label);
            cb->SetForegroundColour(theme::TermFg());
            cb->SetBackgroundColour(theme::CmdBarBg());
            cb->SetValue(initial);
            cb->Bind(wxEVT_CHECKBOX, [on_toggle, cb](wxCommandEvent&) { on_toggle(cb->GetValue()); });
            debug_row->Add(cb, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
            return cb;
        };
        add_chk(wxS("HEX显示"), false, [target](bool v) { target->serial_hex_display = v; });
        add_chk(wxS("时间戳"), false, [target](bool v) { target->serial_timestamps = v; });
        add_chk(wxS("回显"), false, [target](bool v) { target->serial_local_echo = v; });
        tab.serial_auto_login_cb = add_chk(wxS("自动登录"), tab.session.serial_auto_login && !tab.session.serial_username.empty(),
            [target](bool v) { target->auto_login.SetEnabled(v); });
        tab.serial_auto_login_cb->Enable(!tab.session.serial_username.empty());
        tab.serial_auto_login_cb->SetToolTip(tab.session.serial_username.empty()
            ? wxS("在“编辑会话”中填写串口用户名后可启用自动登录")
            : wxS("检测到 login: / Password: 时自动登录（支持重启后自动重登）"));
        add_chk("DTR", true, [target](bool v) { if (target->serial_client) target->serial_client->SetDtr(v); });
        add_chk("RTS", true, [target](bool v) { if (target->serial_client) target->serial_client->SetRts(v); });

        auto add_dbg_btn = [&](const wxString& label, const wxString& tip, auto handler) {
            auto* b = new wxButton(command_panel, wxID_ANY, label, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
            b->SetToolTip(tip);
            b->Bind(wxEVT_BUTTON, [handler](wxCommandEvent&) { handler(); });
            debug_row->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
        };
        add_dbg_btn("Break", wxS("发送 250ms 串口 Break 信号（用于 U-Boot / SysRq / 路由器中断）"), [target] {
            if (target->serial_client && target->serial_client->Connected()) target->serial_client->SendBreak(250);
        });
        add_dbg_btn(wxS("清零"), wxS("清零 RX / TX 字节统计"), [target] {
            if (target->serial_client) { target->serial_client->ResetCounters(); target->last_rx_shown = UINT64_MAX; }
        });
        add_dbg_btn(wxS("清屏"), wxS("清空当前串口终端显示缓冲区"), [target] {
            target->terminal->Clear();
            target->serial_at_line_start = true;
        });
        add_dbg_btn(wxS("保存日志…"), wxS("导出已接收的串口输出日志到本地文件"), [this, target] {
            SaveSerialLog(*target);
        });
        cmd_pad->Add(debug_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(6));
    }

    auto* cmd_outer = new wxBoxSizer(wxHORIZONTAL);

    // Framed command input box
    auto* input_border = new wxPanel(command_panel);
    input_border->SetBackgroundColour(theme::CmdBorder());
    auto* border_sizer = new wxBoxSizer(wxVERTICAL);
    auto* input_inner = new wxPanel(input_border);
    input_inner->SetBackgroundColour(theme::CmdInputBg());
    auto* inner_sizer = new wxBoxSizer(wxHORIZONTAL);

    tab.command = new CommandTextCtrl(input_inner);
    tab.command->SetFont(wxFont(wxFontInfo(10).FaceName("Cascadia Mono").Family(wxFONTFAMILY_TELETYPE)));
    tab.command->SetBackgroundColour(theme::CmdInputBg());
    tab.command->SetForegroundColour(theme::TermFg());
    tab.command->SetToolTip(is_serial
        ? wxS("串口发送区（Enter 或 Ctrl+Enter 发送，Shift+Enter 换行，Alt+↑/↓ 切换历史；勾选 HEX 发送可发十六进制帧如 AA 55 01）")
        : wxS("命令输入（Enter 或 Ctrl+Enter 发送，Shift+Enter 换行，Alt+↑/↓ 切换历史）"));

    auto submit_from_box = [this, target](bool confirm_multi) {
        const auto text = target->command->GetValue().ToStdString(wxConvUTF8);
        if (ExecuteCommands(*target, text, confirm_multi)) {
            std::erase(target->cmd_history, text);
            target->cmd_history.push_front(text);
            while (target->cmd_history.size() > 30) target->cmd_history.pop_back();
            target->history_cursor = -1;
            if (!target->serial_auto_send) target->command->Clear();
            target->command->SetFocus();
        }
    };

    tab.command->Bind(wxEVT_CHAR_HOOK, [target, submit_from_box](wxKeyEvent& event) {
        const auto code = event.GetKeyCode();
        if (event.ControlDown() && !event.AltDown() && !event.ShiftDown() && (code == WXK_RETURN || code == WXK_NUMPAD_ENTER)) {
            submit_from_box(false);
            return;
        }
        if (event.AltDown() && !event.ControlDown() && (code == WXK_UP || code == WXK_DOWN)) {
            if (!target->cmd_history.empty()) {
                if (code == WXK_UP) {
                    target->history_cursor = std::min<int>(static_cast<int>(target->cmd_history.size()) - 1, target->history_cursor + 1);
                } else {
                    target->history_cursor = std::max<int>(-1, target->history_cursor - 1);
                }
                target->command->ChangeValue(target->history_cursor >= 0
                    ? wxString::FromUTF8(target->cmd_history[target->history_cursor]) : wxString());
                target->command->SetInsertionPointEnd();
            }
            return;
        }
        event.Skip();
    });

    tab.command->Bind(wxEVT_CHAR, [target, submit_from_box](wxKeyEvent& event) {
        if (!event.AltDown() && (event.GetKeyCode() == WXK_RETURN || event.GetKeyCode() == WXK_NUMPAD_ENTER)) {
            if (event.ShiftDown()) target->command->WriteText("\n");
            else submit_from_box(false);
            return;
        }
        event.Skip();
    });

    inner_sizer->Add(tab.command, 1, wxEXPAND | wxALL, FromDIP(4));
    input_inner->SetSizer(inner_sizer);
    border_sizer->Add(input_inner, 1, wxEXPAND | wxALL, 1);
    input_border->SetSizer(border_sizer);
    cmd_outer->Add(input_border, 1, wxEXPAND | wxRIGHT, FromDIP(6));

    auto* right_btns = new wxBoxSizer(wxHORIZONTAL);

    if (is_serial) {
        auto* hex_send_cb = new wxCheckBox(command_panel, wxID_ANY, wxS("HEX发"));
        hex_send_cb->SetForegroundColour(theme::TermFg());
        hex_send_cb->SetBackgroundColour(theme::CmdBarBg());
        hex_send_cb->Bind(wxEVT_CHECKBOX, [target, hex_send_cb](wxCommandEvent&) { target->serial_hex_send = hex_send_cb->GetValue(); });
        right_btns->Add(hex_send_cb, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

        auto* eol_choice = new wxChoice(command_panel, wxID_ANY);
        eol_choice->Append("\\r\\n");
        eol_choice->Append("\\n");
        eol_choice->Append("\\r");
        eol_choice->Append(wxS("无行尾"));
        eol_choice->SetSelection(0);
        eol_choice->SetToolTip(wxS("文本发送时附加的行尾结束符"));
        eol_choice->Bind(wxEVT_CHOICE, [target, eol_choice](wxCommandEvent&) { target->serial_line_ending = eol_choice->GetSelection(); });
        right_btns->Add(eol_choice, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

        auto* auto_cb = new wxCheckBox(command_panel, wxID_ANY, wxS("定时"));
        auto_cb->SetForegroundColour(theme::TermFg());
        auto_cb->SetBackgroundColour(theme::CmdBarBg());
        auto_cb->SetToolTip(wxS("按设定周期自动循环发送输入框内容"));
        auto* auto_ms = new wxSpinCtrl(command_panel, wxID_ANY, "1000", wxDefaultPosition, FromDIP(wxSize(68, -1)), wxSP_ARROW_KEYS, 100, 60000, 1000);
        auto_ms->SetToolTip(wxS("定时发送周期（毫秒）"));
        auto_ms->Bind(wxEVT_SPINCTRL, [target, auto_ms](wxSpinEvent&) { target->serial_auto_ms = auto_ms->GetValue(); });
        auto_cb->Bind(wxEVT_CHECKBOX, [target, auto_cb, auto_ms](wxCommandEvent&) {
            target->serial_auto_ms = auto_ms->GetValue();
            target->serial_auto_send = auto_cb->GetValue();
            target->next_auto_send = std::chrono::steady_clock::now();
        });
        right_btns->Add(auto_cb, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
        right_btns->Add(auto_ms, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    }

    auto* hist_btn = new wxButton(command_panel, wxID_ANY, wxS("历史"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    hist_btn->SetToolTip(wxS("查看本会话最近发送的命令（Alt+↑/↓）"));
    hist_btn->Bind(wxEVT_BUTTON, [target, hist_btn](wxCommandEvent&) {
        wxMenu menu;
        if (target->cmd_history.empty()) {
            menu.Append(wxID_ANY, wxS("暂无已发送命令"))->Enable(false);
        } else {
            int id = 3000;
            for (const auto& item : target->cmd_history) {
                auto single = wxString::FromUTF8(item);
                single.Replace("\r", " ");
                single.Replace("\n", " ↵ ");
                if (single.length() > 64) single = single.Left(64) + wxS("…");
                menu.Append(id, single);
                menu.Bind(wxEVT_MENU, [target, item](wxCommandEvent&) {
                    target->command->SetValue(wxString::FromUTF8(item));
                    target->command->SetInsertionPointEnd();
                    target->command->SetFocus();
                }, id);
                ++id;
            }
        }
        hist_btn->PopupMenu(&menu, 0, hist_btn->GetSize().y);
    });
    right_btns->Add(hist_btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));

    auto* quick_btn = new wxButton(command_panel, wxID_ANY, wxS("快捷 ▾"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    quick_btn->SetToolTip(wxS("快速发送或保存快捷命令"));
    quick_btn->Bind(wxEVT_BUTTON, [this, target, quick_btn](wxCommandEvent&) {
        wxMenu menu;
        menu.Append(3500, wxS("+ 将当前输入保存为快捷命令…"));
        menu.Bind(wxEVT_MENU, [this, target](wxCommandEvent&) {
            EditQuickCommand({}, target->command->GetValue().ToStdString(wxConvUTF8));
        }, 3500);
        if (!vault_.quick_commands.empty()) {
            menu.AppendSeparator();
            int id = 3501;
            for (const auto& qc : vault_.quick_commands) {
                menu.Append(id, wxString::FromUTF8(qc.name));
                menu.Bind(wxEVT_MENU, [this, target, cid = qc.id](wxCommandEvent&) {
                    const auto f = std::find_if(vault_.quick_commands.begin(), vault_.quick_commands.end(), [&](const auto& e) { return e.id == cid; });
                    if (f != vault_.quick_commands.end()) ExecuteCommands(*target, f->command, false);
                }, id);
                ++id;
            }
        }
        quick_btn->PopupMenu(&menu, 0, quick_btn->GetSize().y);
    });
    right_btns->Add(quick_btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));

    auto* execute = new wxButton(command_panel, wxID_ANY, is_serial ? wxS("发送") : wxS("执行"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    execute->SetBitmap(theme::IconBundle(theme::UiIcon::Connect, 14));
    execute->Bind(wxEVT_BUTTON, [this, target](wxCommandEvent&) {
        ExecuteCommands(*target, target->command->GetValue().ToStdString(wxConvUTF8), !target->IsSerial());
    });
    execute->Bind(wxEVT_UPDATE_UI, [target](wxUpdateUIEvent& event) {
        event.Enable(target->IsConnected() && target->command->GetLastPosition() > 0);
    });
    right_btns->Add(execute, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));

    auto* clear = new wxButton(command_panel, wxID_ANY, wxS("清空"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    clear->Bind(wxEVT_BUTTON, [target](wxCommandEvent&) {
        target->command->Clear();
        target->command->SetFocus();
    });
    right_btns->Add(clear, 0, wxALIGN_CENTER_VERTICAL);

    cmd_outer->Add(right_btns, 0, wxALIGN_CENTER_VERTICAL);
    cmd_pad->Add(cmd_outer, 1, wxEXPAND | wxALL, FromDIP(6));
    command_panel->SetSizer(cmd_pad);

    cmd_splitter->SplitHorizontally(tab.terminal, command_panel, -FromDIP(is_serial ? 96 : 58));

    // Bottom Workbench Sub-Tabs
    tab.bottom_book = new wxAuiNotebook(tab.workbench_splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxBORDER_NONE);
    tab.bottom_book->SetArtProvider(new theme::MapleTabArt(true));

    // Quick Commands Sub-Tab (shared by both SSH and Serial)
    auto* qc_page = new wxPanel(tab.bottom_book);
    qc_page->SetBackgroundColour(theme::SurfaceBg());
    auto* qc_sizer = new wxBoxSizer(wxVERTICAL);
    auto* qc_top = new wxPanel(qc_page);
    qc_top->SetBackgroundColour(theme::ChromeBg());
    auto* qc_bar = new wxBoxSizer(wxHORIZONTAL);
    auto* qc_hint = new wxStaticText(qc_top, wxID_ANY, wxS("点击快捷按钮直接向当前终端发送命令；右键按钮可编辑或删除。所有会话共享并随 WebDAV 备份。"));
    qc_hint->SetForegroundColour(theme::TextSecondary());
    qc_bar->Add(qc_hint, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    auto* add_qc = new wxButton(qc_top, wxID_ANY, wxS("+ 新增快捷命令…"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    add_qc->Bind(wxEVT_BUTTON, [this, target](wxCommandEvent&) {
        EditQuickCommand({}, target->command->GetValue().ToStdString(wxConvUTF8));
    });
    add_qc->Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& ev) { ev.Enable(!job_); });
    qc_bar->Add(add_qc, 0, wxALIGN_CENTER_VERTICAL);
    auto* qc_bar_wrap = new wxBoxSizer(wxVERTICAL);
    qc_bar_wrap->Add(qc_bar, 0, wxEXPAND | wxALL, FromDIP(6));
    qc_top->SetSizer(qc_bar_wrap);
    qc_sizer->Add(qc_top, 0, wxEXPAND);

    auto* qc_div = new wxPanel(qc_page, wxID_ANY, wxDefaultPosition, wxSize(-1, 1));
    qc_div->SetBackgroundColour(theme::BorderColor());
    qc_sizer->Add(qc_div, 0, wxEXPAND);

    tab.shortcuts = new wxScrolledWindow(qc_page, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_NONE);
    tab.shortcuts->SetBackgroundColour(theme::SurfaceBg());
    tab.shortcuts->SetScrollRate(0, FromDIP(12));
    tab.shortcuts->SetSizer(new wxWrapSizer(wxHORIZONTAL));
    qc_sizer->Add(tab.shortcuts, 1, wxEXPAND | wxALL, FromDIP(10));
    qc_page->SetSizer(qc_sizer);

    if (!is_serial) {
        auto files_getter = [target] {
            if (!target->client) throw std::runtime_error("SSH 未连接");
            return target->client->Files();
        };
        auto monitor_getter = [target] {
            if (!target->client) throw std::runtime_error("SSH 未连接");
            return target->client->Monitor();
        };
        auto sender_fn = [target](std::string command) {
            return target->client && target->client->Send(std::move(command));
        };

        tab.files_panel = new FileBrowserPanel(tab.bottom_book, files_getter, sender_fn, [this] {
            if (files_visible_) ToggleFiles();
        });
        tab.monitor_panel = new SystemMonitorPanel(tab.bottom_book, tab.session.host, monitor_getter);
        tab.docker_panel = new DockerMonitorPanel(tab.bottom_book, monitor_getter, sender_fn);
        tab.docker_page = tab.docker_panel;

        tab.bottom_book->AddPage(tab.files_panel, wxS("文件管理"), true, theme::IconBundle(theme::UiIcon::FolderYellow, 14));
        tab.bottom_book->AddPage(tab.monitor_panel, wxS("系统监控"), false, theme::IconBundle(theme::UiIcon::ServerOnline, 14));
        tab.bottom_book->AddPage(tab.docker_panel, wxS("Docker 容器"), false, theme::IconBundle(theme::UiIcon::DotGreen, 14));
        tab.bottom_book->AddPage(qc_page, wxS("快捷命令"), false, theme::IconBundle(theme::UiIcon::Connect, 14));
        tab.bottom_height = FromDIP(285);
    } else {
        tab.bottom_book->AddPage(qc_page, wxS("快捷命令"), true, theme::IconBundle(theme::UiIcon::Connect, 14));
        tab.bottom_height = FromDIP(145);
    }

    tab.workbench_splitter->SplitHorizontally(cmd_splitter, tab.bottom_book, -tab.bottom_height);
    if (!files_visible_) tab.workbench_splitter->Unsplit(tab.bottom_book);

    auto* page_layout = new wxBoxSizer(wxVERTICAL);
    page_layout->Add(tab.workbench_splitter, 1, wxEXPAND);
    tab.page->SetSizer(page_layout);
}

void MainFrame::RefreshQuickCommands() {
    for (auto& tab : tabs_) {
        auto* target = tab.get();
        auto* layout = tab->shortcuts->GetSizer();
        layout->Clear(true);
        for (const auto& command : vault_.quick_commands) {
            auto* button = new wxButton(tab->shortcuts, wxID_ANY, wxString::FromUTF8(command.name));
            button->SetToolTip(wxString::FromUTF8(command.command) + wxS("\n点击直接发送；右键编辑或删除"));
            button->Bind(wxEVT_BUTTON, [this, target, id = command.id](wxCommandEvent&) {
                const auto found = std::find_if(vault_.quick_commands.begin(), vault_.quick_commands.end(), [&](const auto& entry) { return entry.id == id; });
                if (found != vault_.quick_commands.end()) ExecuteCommands(*target, found->command, false);
            });
            button->Bind(wxEVT_CONTEXT_MENU, [this, button, id = command.id](wxContextMenuEvent&) {
                wxMenu menu;
                menu.Append(wxID_EDIT, wxS("编辑快捷命令…"));
                menu.Append(wxID_DELETE, wxS("删除快捷命令…"));
                menu.Enable(wxID_EDIT, !job_);
                menu.Enable(wxID_DELETE, !job_);
                menu.Bind(wxEVT_MENU, [this, id](wxCommandEvent&) { EditQuickCommand(id); }, wxID_EDIT);
                menu.Bind(wxEVT_MENU, [this, id](wxCommandEvent&) { DeleteQuickCommand(id); }, wxID_DELETE);
                button->PopupMenu(&menu);
            });
            layout->Add(button, 0, wxRIGHT | wxBOTTOM, FromDIP(8));
        }
        tab->shortcuts->FitInside();
        tab->shortcuts->Layout();
        tab->page->Layout();
    }
}

void MainFrame::EditQuickCommand(const std::string& id, const std::string& initial) {
    if (job_) return;
    QuickCommand command;
    if (id.empty()) command.command = initial;
    else {
        const auto found = std::find_if(vault_.quick_commands.begin(), vault_.quick_commands.end(), [&](const auto& entry) { return entry.id == id; });
        if (found == vault_.quick_commands.end()) return;
        command = *found;
    }
    QuickCommandDialog dialog(this, command);
    if (dialog.ShowModal() != wxID_OK) return;
    auto updated = vault_;
    command = dialog.Result();
    if (id.empty()) updated.quick_commands.push_back(command);
    else for (auto& entry : updated.quick_commands) if (entry.id == id) entry = command;
    try { ValidateCatalog(updated); Save(std::move(updated)); }
    catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::DeleteQuickCommand(const std::string& id) {
    if (job_) return;
    const auto found = std::find_if(vault_.quick_commands.begin(), vault_.quick_commands.end(), [&](const auto& command) { return command.id == id; });
    if (found == vault_.quick_commands.end()) return;
    if (wxMessageBox(wxS("删除快捷命令“") + wxString::FromUTF8(found->name) + wxS("”？"), wxS("删除快捷命令"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES) return;
    auto updated = vault_;
    std::erase_if(updated.quick_commands, [&](const auto& command) { return command.id == id; });
    Save(std::move(updated));
}

bool MainFrame::ExecuteCommands(Tab& tab, std::string_view text, bool confirm_multiline) {
    try {
        if (!tab.IsConnected()) throw std::runtime_error(tab.IsSerial() ? "串口未打开，数据未发送" : "当前会话尚未连接，命令未发送");
        if (tab.IsSerial()) {
            std::string payload;
            if (tab.serial_hex_send) {
                payload = ParseHexInput(text);
            } else {
                if (text.empty()) throw std::runtime_error("发送内容为空");
                payload = PrepareSerialTextPayload(text, tab.serial_line_ending);
            }
            if (!tab.SendBytes(payload)) throw std::runtime_error("串口已关闭，数据未发送");
            if (tab.serial_local_echo) {
                tab.terminal->Feed(tab.serial_hex_display ? FormatHexDump(payload) : payload);
            }
            SetStatusText(wxString::FromUTF8(tab.session.name) + wxString::Format(wxS("：已发送 %zu 字节"), payload.size()), 0);
            return true;
        }
        const auto commands = PrepareCommands(text);
        if (confirm_multiline && commands.lines > 1) {
            const auto message = wxString::Format(wxS("将向 %s（%s:%u）发送 %zu 行命令。\n命令可能立即执行，确认继续？"),
                wxString::FromUTF8(tab.session.name), wxString::FromUTF8(tab.session.host), static_cast<unsigned int>(tab.session.port), commands.lines);
            if (wxMessageBox(message, wxS("执行多行命令"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return false;
        }
        if (!tab.SendBytes(commands.input)) throw std::runtime_error("当前会话已断开，命令未发送");
        SetStatusText(wxString::FromUTF8(tab.session.name) + wxS("：命令已发送"), 0);
        tab.terminal->SetFocus();
        return true;
    } catch (const std::exception& error) {
        if (tab.serial_auto_send) {
            tab.serial_auto_send = false;
            SetStatusText(wxString::FromUTF8(error.what()), 0);
        } else {
            ShowError(error);
        }
        return false;
    }
}

void MainFrame::Settings() {
    if (job_) return;
    WebDavDialog dialog(this, vault_.webdav);
    if (dialog.ShowModal() != wxID_OK) return;
    auto updated = vault_;
    updated.webdav = dialog.Result();
    Save(std::move(updated));
}

void MainFrame::Launch(const std::shared_ptr<Job>& job, std::function<void(Job&)> work) {
    if (job_) return;
    if (background_.joinable()) background_.join();
    job_ = job;
    SetStatusText(wxS("正在处理，可在备份菜单取消网络操作…"), 0);
    background_ = std::jthread([job, work = std::move(work)] {
        try { work(*job); } catch (const std::exception& error) { job->error = error.what(); }
        job->done.store(true, std::memory_order_release);
    });
}

void MainFrame::Save(Vault updated, bool recovery_copy) {
    auto job = std::make_shared<Job>();
    job->kind = JobKind::Save;
    job->vault = std::move(updated);
    Launch(job, [this, recovery_copy](Job& state) {
        if (recovery_copy) storage_.SaveRecoveryCopy();
        storage_.Save(state.vault);
    });
}

void MainFrame::Backup() {
    if (job_) return;
    try {
        auto job = std::make_shared<Job>();
        job->kind = JobKind::Backup;
        job->client = std::make_shared<WebDavClient>(vault_.webdav);
        job->name = WebDavClient::NewBackupName();
        const int max_backups = std::clamp(vault_.webdav.max_backups, 1, MaxBackupLimit);
        const auto prompt = wxString::Format(
            wxS("将会话（含串口配置）、SSH 密码、私钥和快捷命令上传到所设置的 WebDAV。\n云端最多保留 %d 份备份，超出将自动删除最旧备份（不包含本机指纹或 WebDAV 登录资料）。\n确认备份？"),
            max_backups);
        if (wxMessageBox(prompt, wxS("手动备份"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES) return;
        auto catalog = vault_;
        catalog.webdav = {};
        Launch(job, [catalog = std::move(catalog), max_backups](Job& state) {
            const auto content = SerializeBackup(catalog);
            state.client->Upload(state.name, Bytes(content.begin(), content.end()));
            try {
                state.prune = state.client->PruneOldBackups(max_backups, state.name);
            } catch (const std::exception& error) {
                state.prune.error = error.what();
            }
        });
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::Restore() {
    if (job_) return;
    try {
        auto job = std::make_shared<Job>();
        job->kind = JobKind::List;
        job->client = std::make_shared<WebDavClient>(vault_.webdav);
        Launch(job, [](Job& state) { state.names = state.client->List(); });
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::StartDownload(const std::string& name) {
    try {
        auto job = std::make_shared<Job>();
        job->kind = JobKind::Download;
        job->name = name;
        job->client = std::make_shared<WebDavClient>(vault_.webdav);
        Launch(job, [](Job& state) {
            const auto content = state.client->Download(state.name);
            state.restored = ParseBackup(std::string(content.begin(), content.end()));
        });
    } catch (const std::exception& error) { ShowError(error); }
}

void MainFrame::CompleteJob() {
    if (!job_ || !job_->done.load(std::memory_order_acquire)) return;
    if (background_.joinable()) background_.join();
    auto completed = std::move(job_);
    SetStatusText(wxS("就绪"), 0);
    if (!completed->error.empty()) { std::runtime_error error(completed->error); ShowError(error); return; }
    switch (completed->kind) {
        case JobKind::Save:
            vault_ = std::move(completed->vault);
            BuildTree();
            RefreshQuickCommands();
            SetStatusText(wxS("配置已保存"), 0);
            break;
        case JobKind::Backup: {
            const int limit = std::clamp(vault_.webdav.max_backups, 1, MaxBackupLimit);
            wxString message = wxS("备份已上传并通过回读校验：\n") + wxString::FromUTF8(completed->name);
            if (!completed->prune.deleted.empty()) {
                message += wxString::Format(wxS("\n\n已自动清理 %zu 份超额旧备份（当前保留上限：%d 份）。"),
                    completed->prune.deleted.size(), limit);
            }
            if (!completed->prune.error.empty()) {
                message += wxS("\n\n注意：旧备份清理未完全完成：") + wxString::FromUTF8(completed->prune.error);
            }
            wxMessageBox(message, wxS("备份成功"), wxOK | wxICON_INFORMATION, this);
            break;
        }
        case JobKind::List: {
            if (completed->names.empty()) { wxMessageBox(wxS("该目录没有 MapleSSH 备份"), wxS("管理云端备份"), wxOK | wxICON_INFORMATION, this); break; }
            BackupManagerDialog dialog(this, vault_.webdav, completed->names);
            if (dialog.ShowModal() == wxID_OK && !dialog.SelectedBackup().empty()) {
                StartDownload(dialog.SelectedBackup());
            }
            break;
        }
        case JobKind::Download: {
            const auto message = wxString::Format(wxS("备份含 %zu 条会话、%zu 条凭据、%zu 条快捷命令。\n将替换当前会话、凭据和快捷命令列表，并先保留本机副本。\n本机指纹、WebDAV 设置和已打开连接保持不变。继续？"),
                completed->restored.sessions.size(), completed->restored.credentials.size(), completed->restored.quick_commands.size());
            if (wxMessageBox(message, wxS("确认恢复"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) break;
            auto updated = vault_;
            updated.sessions = std::move(completed->restored.sessions);
            updated.credentials = std::move(completed->restored.credentials);
            updated.quick_commands = std::move(completed->restored.quick_commands);
            Save(std::move(updated), true);
            break;
        }
    }
}

void MainFrame::Poll(wxTimerEvent&) {
    if (polling_) return;
    polling_ = true;
    struct Guard { bool& flag; ~Guard() { flag = false; } } guard{polling_};

    bool connection_changed = false;
    const auto now = std::chrono::steady_clock::now();

    for (auto& tab : tabs_) {
        if (tab->IsSerial()) {
            if (tab->serial_client) {
                const auto now_ms = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
                for (const auto& event : tab->serial_client->Drain()) {
                    if (event.kind == SerialEventKind::Output) {
                        if (tab->serial_hex_display) {
                            const auto prefix = tab->serial_timestamps ? (CurrentTimestampPrefix() + "\r\n") : std::string{};
                            tab->terminal->Feed(prefix + FormatHexDump(event.text));
                        } else if (tab->serial_timestamps) {
                            tab->terminal->Feed(ApplyLineTimestamps(event.text, tab->serial_at_line_start, CurrentTimestampPrefix()));
                        } else {
                            tab->terminal->Feed(event.text);
                        }
                        if (tab->serial_client->Connected()) {
                            const auto action = tab->auto_login.OnOutput(event.text, now_ms);
                            if (!action.send_bytes.empty()) tab->serial_client->Send(action.send_bytes);
                            if (!action.status_notice.empty()) SetStatusText(wxString::FromUTF8(action.status_notice), 0);
                        }
                    } else {
                        const auto page = notebook_->GetPageIndex(tab->page);
                        if (page != wxNOT_FOUND) {
                            notebook_->SetPageText(page, wxString::FromUTF8(tab->session.name + " · " + event.text));
                        }
                        tab->terminal->FeedStatus(event.text);
                        SetStatusText(wxString::FromUTF8(tab->session.name + "：" + event.text), 0);
                        connection_changed = true;
                    }
                }
                if (tab->serial_client->Connected()) {
                    const auto tick_action = tab->auto_login.OnTick(now_ms);
                    if (!tick_action.send_bytes.empty()) tab->serial_client->Send(tick_action.send_bytes);
                    if (!tick_action.status_notice.empty()) SetStatusText(wxString::FromUTF8(tick_action.status_notice), 0);
                }
                if (tab->serial_stats) {
                    const auto rx = tab->serial_client->RxBytes();
                    const auto tx = tab->serial_client->TxBytes();
                    if (rx != tab->last_rx_shown || tx != tab->last_tx_shown) {
                        tab->last_rx_shown = rx;
                        tab->last_tx_shown = tx;
                        tab->serial_stats->SetLabel(wxString::FromUTF8(
                            FormatSerialSummary(tab->session) + "   |   RX: " + FormatHumanBytes(rx) + "   TX: " + FormatHumanBytes(tx)));
                    }
                }
                if (tab->serial_auto_send && tab->serial_client->Connected() && now >= tab->next_auto_send) {
                    const auto text = tab->command->GetValue().ToStdString(wxConvUTF8);
                    if (!text.empty()) ExecuteCommands(*tab, text, false);
                    tab->next_auto_send = now + std::chrono::milliseconds(std::clamp(tab->serial_auto_ms, 100, 60000));
                }
            }
        } else if (tab->client) {
            for (const auto& event : tab->client->Drain()) {
                if (event.kind == SshEventKind::Output) {
                    tab->terminal->Feed(event.text);
                } else if (event.kind == SshEventKind::State) {
                    const auto page = notebook_->GetPageIndex(tab->page);
                    if (page != wxNOT_FOUND) {
                        notebook_->SetPageText(page, wxString::FromUTF8(tab->session.name + " · " + event.text));
                    }
                    tab->terminal->FeedStatus(event.text);
                    SetStatusText(wxString::FromUTF8(tab->session.name + "：" + event.text), 0);
                    connection_changed = true;
                } else {
                    bool accepted = false;
                    try {
                        const auto trust = keys_.Check(tab->session.host, tab->session.port, event.algorithm, event.key);
                        if (trust == Trust::Match) accepted = true;
                        else if (trust == Trust::Mismatch) wxMessageBox(wxS("服务器主机密钥与本机记录不一致，已阻止认证。\n请通过可信通道核实服务器身份，不要直接忽略。"), wxS("主机密钥变化"), wxOK | wxICON_ERROR, this);
                        else {
                            const auto prompt = wxString::FromUTF8(tab->session.host + ":" + std::to_string(tab->session.port) + "\n" + event.algorithm + "\n" + event.text + "\n\n请通过可信通道核实以上指纹。是否信任并仅在本机保存？");
                            accepted = wxMessageBox(prompt, wxS("首次连接：确认服务器身份"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) == wxYES;
                            if (accepted) keys_.Accept(tab->session.host, tab->session.port, event.algorithm, event.key);
                        }
                    } catch (const std::exception& error) { accepted = false; ShowError(error); }
                    tab->client->ConfirmHost(accepted);
                }
            }
        }

        const bool online = tab->IsConnected();
        if (online != tab->last_online_icon) {
            tab->last_online_icon = online;
            connection_changed = true;
            const auto page = notebook_->GetPageIndex(tab->page);
            if (page != wxNOT_FOUND) {
                const auto ic = tab->IsSerial()
                    ? (online ? theme::UiIcon::SerialOnline : theme::UiIcon::SerialIdle)
                    : (online ? theme::UiIcon::ServerOnline : theme::UiIcon::ServerIdle);
                notebook_->SetPageBitmap(page, theme::IconBundle(ic, 16));
            }
        }
    }

    if (connection_changed) {
        UpdateSessionIcons();
    }

    for (auto& tab : tabs_) {
        if (tab->IsSerial()) continue;
        const bool connected = tab->IsConnected();
        if (tab->files_panel) tab->files_panel->Poll(connected);
        if (tab->monitor_panel) tab->monitor_panel->Poll(connected);
        if (tab->docker_panel) {
            const bool docker_tab_active = (tab->bottom_book->GetCurrentPage() == tab->docker_page);
            tab->docker_panel->Poll(connected, docker_tab_active);
        }
    }

    CompleteJob();
}

void MainFrame::Close(wxCloseEvent& event) {
    if (!relaunching_for_update_ && event.CanVeto() && (!tabs_.empty() || job_) &&
        wxMessageBox(wxS("退出将断开所有 SSH / 串口连接并取消进行中的网络操作。确认退出？"), wxS("退出 MapleSSH"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES) {
        event.Veto();
        return;
    }
    mcp_accepting_ = false;
    CancelMcpApprovals();
    timer_.Stop();
    if (job_ && job_->client) job_->client->Cancel();
    event.Skip();
}

} // namespace maple
