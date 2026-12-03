#include "file_browser.hpp"
#include "file_paths.hpp"
#include "monitor_client.hpp"
#include "ui_theme.hpp"
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/imaglist.h>
#include <algorithm>
#include <cctype>
#include <ctime>

namespace maple {
namespace {

class PathTreeData final : public wxTreeItemData {
public:
    explicit PathTreeData(std::string p) : path(std::move(p)) {}
    std::string path;
};

wxString FormatModifiedTime(std::uint64_t epoch_sec) {
    if (epoch_sec == 0) return wxS("-");
    const auto raw = static_cast<std::time_t>(epoch_sec);
    std::tm local_tm{};
    if (localtime_s(&local_tm, &raw) != 0) return wxS("-");
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y/%m/%d %H:%M", &local_tm);
    return wxString::FromUTF8(buf);
}

bool IsCodeLikeExtension(std::string_view name) {
    const auto dot = name.find_last_of('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(name.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == "sh" || ext == "py" || ext == "js" || ext == "ts" || ext == "json" ||
           ext == "yml" || ext == "yaml" || ext == "toml" || ext == "conf" || ext == "ini" ||
           ext == "xml" || ext == "sql" || ext == "go" || ext == "rs" || ext == "cpp" ||
           ext == "c" || ext == "h" || ext == "md" || ext == "env" || ext == "service";
}

wxString DescribeFileType(const RemoteFile& entry) {
    if (entry.directory) return wxS("文件夹");
    if (entry.symlink) return wxS("符号链接");
    if (!entry.regular) return wxS("特殊文件");
    const auto dot = entry.name.find_last_of('.');
    if (dot != std::string::npos && dot + 1 < entry.name.size()) {
        std::string ext = entry.name.substr(dot + 1);
        if (ext.size() <= 10) {
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            return wxString::FromUTF8(ext) + wxS(" 文件");
        }
    }
    return wxS("普通文件");
}

wxString DescribeOwner(const RemoteFile& entry) {
    if (entry.name == "..") return wxEmptyString;
    if (!entry.has_ids) return wxS("-");
    auto name_for = [](std::uint32_t id) -> std::string {
        if (id == 0) return "root";
        return std::to_string(id);
    };
    return wxString::FromUTF8(name_for(entry.uid) + "/" + name_for(entry.gid));
}

} // namespace

FileBrowserPanel::FileBrowserPanel(wxWindow* parent, std::function<std::shared_ptr<SftpClient>()> files,
    std::function<bool(std::string)> sender, std::function<void()> hide)
    : wxPanel(parent), files_(std::move(files)), sender_(std::move(sender)) {
    SetBackgroundColour(theme::SurfaceBg());
    SetForegroundColour(theme::TextPrimary());

    auto* root_layout = new wxBoxSizer(wxVERTICAL);

    // Top FinalShell-style path + action bar
    auto* toolbar_panel = new wxPanel(this);
    toolbar_panel->SetBackgroundColour(theme::ChromeBg());
    auto* bar = new wxBoxSizer(wxHORIZONTAL);

    path_ = new wxTextCtrl(toolbar_panel, wxID_ANY, "/", wxDefaultPosition, FromDIP(wxSize(240, -1)), wxTE_PROCESS_ENTER);
    path_->SetFont(wxFont(wxFontInfo(9).FaceName("Cascadia Mono").Family(wxFONTFAMILY_TELETYPE)));
    path_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { Browse(path_->GetValue().ToStdString(wxConvUTF8)); });
    bar->Add(path_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    actions_.push_back(path_);

    auto make_btn = [&](const wxString& label, std::optional<theme::UiIcon> icon, const wxString& tip, auto handler) {
        auto* btn = new wxButton(toolbar_panel, wxID_ANY, label, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        if (icon) btn->SetBitmap(theme::IconBundle(*icon, 14));
        btn->SetToolTip(tip);
        btn->Bind(wxEVT_BUTTON, [this, handler](wxCommandEvent&) {
            try { handler(); } catch (const std::exception& error) { Error(error); }
        });
        bar->Add(btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
        actions_.push_back(btn);
        return btn;
    };

    auto* hist_btn = new wxButton(toolbar_panel, wxID_ANY, wxS("历史"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    hist_btn->SetToolTip(wxS("查看最近访问过的远程目录"));
    hist_btn->Bind(wxEVT_BUTTON, [this, hist_btn](wxCommandEvent&) { ShowHistoryMenu(hist_btn); });
    bar->Add(hist_btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    actions_.push_back(hist_btn);

    make_btn(wxS("刷新"), theme::UiIcon::Refresh, wxS("重新加载当前远程目录"), [this] { Browse(directory_); });
    make_btn(wxS("上级"), theme::UiIcon::UpDir, wxS("返回上一级目录"), [this] { Browse(RemoteParent(directory_)); });
    make_btn(wxS("上传文件…"), theme::UiIcon::CloudUpload, wxS("上传本机普通文件到当前远程目录"), [this] { Upload(); });
    make_btn(wxS("上传目录…"), theme::UiIcon::FolderYellow, wxS("递归上传本机文件夹到当前远程目录"), [this] { UploadDirectory(); });
    make_btn(wxS("下载…"), theme::UiIcon::CloudDownload, wxS("下载所选远程文件或递归下载所选目录到本机"), [this] { Download(); });
    make_btn(wxS("cd 跳转"), std::nullopt, wxS("向终端发送安全引用的 cd 命令切换到当前目录"), [this] { EnterDirectory(directory_); });

    progress_ = new wxGauge(toolbar_panel, wxID_ANY, 100, wxDefaultPosition, FromDIP(wxSize(90, 16)));
    bar->Add(progress_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));

    cancel_ = new wxButton(toolbar_panel, wxID_ANY, wxS("取消"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    cancel_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        try { if (client_ && !watching_.empty()) client_->Cancel(watching_); }
        catch (const std::exception& error) { Error(error); }
    });
    bar->Add(cancel_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

    status_ = new wxStaticText(toolbar_panel, wxID_ANY, wxS("SSH 连接后加载远程目录"), wxDefaultPosition, FromDIP(wxSize(180, -1)), wxST_ELLIPSIZE_END);
    status_->SetForegroundColour(theme::TextSecondary());
    bar->Add(status_, 0, wxALIGN_CENTER_VERTICAL);

    if (hide) {
        auto* hide_btn = new wxButton(toolbar_panel, wxID_ANY, wxS("收起"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        hide_btn->Bind(wxEVT_BUTTON, [hide = std::move(hide)](wxCommandEvent&) { hide(); });
        bar->Add(hide_btn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    }

    auto* bar_wrap = new wxBoxSizer(wxVERTICAL);
    bar_wrap->Add(bar, 0, wxEXPAND | wxALL, FromDIP(6));
    toolbar_panel->SetSizer(bar_wrap);
    root_layout->Add(toolbar_panel, 0, wxEXPAND);

    auto* divider = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, 1));
    divider->SetBackgroundColour(theme::BorderColor());
    root_layout->Add(divider, 0, wxEXPAND);

    // Dual-pane split: Left Folder Tree + Right Detailed File List (FinalShell style)
    auto* split = new theme::FlatSplitterWindow(this, theme::ChromeBg(), theme::BorderColor());
    split->SetMinimumPaneSize(FromDIP(140));
    split->SetSashGravity(0.0);

    const int icon_px = FromDIP(16);
    auto* tree_icons = new wxImageList(icon_px, icon_px, true);
    tree_icons->Add(theme::RenderIcon(theme::UiIcon::FolderYellow, icon_px));

    dir_tree_ = new wxTreeCtrl(split, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_HAS_BUTTONS | wxTR_LINES_AT_ROOT | wxTR_SINGLE | wxBORDER_NONE);
    dir_tree_->SetBackgroundColour(theme::SurfaceAltBg());
    dir_tree_->SetForegroundColour(theme::TextPrimary());
    dir_tree_->AssignImageList(tree_icons);
    dir_tree_->Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent& ev) {
        if (syncing_tree_ || !connected_ || !watching_.empty()) return;
        const auto item = ev.GetItem();
        if (!item.IsOk()) return;
        if (const auto* data = dynamic_cast<PathTreeData*>(dir_tree_->GetItemData(item))) {
            if (data->path != directory_) Browse(data->path);
        }
    });
    actions_.push_back(dir_tree_);

    auto* list_icons = new wxImageList(icon_px, icon_px, true);
    list_icons->Add(theme::RenderIcon(theme::UiIcon::FolderYellow, icon_px)); // 0 folder
    list_icons->Add(theme::RenderIcon(theme::UiIcon::FileGeneric, icon_px));  // 1 file
    list_icons->Add(theme::RenderIcon(theme::UiIcon::FileCode, icon_px));     // 2 code/config
    list_icons->Add(theme::RenderIcon(theme::UiIcon::FileLink, icon_px));     // 3 symlink

    list_ = new wxListCtrl(split, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
    list_->SetBackgroundColour(theme::SurfaceBg());
    list_->SetTextColour(theme::TextPrimary());
    list_->AssignImageList(list_icons, wxIMAGE_LIST_SMALL);
    list_->InsertColumn(0, wxS("文件名 ▲"), wxLIST_FORMAT_LEFT, FromDIP(230));
    list_->InsertColumn(1, wxS("大小"), wxLIST_FORMAT_RIGHT, FromDIP(90));
    list_->InsertColumn(2, wxS("类型"), wxLIST_FORMAT_LEFT, FromDIP(100));
    list_->InsertColumn(3, wxS("修改时间"), wxLIST_FORMAT_LEFT, FromDIP(135));
    list_->InsertColumn(4, wxS("权限"), wxLIST_FORMAT_LEFT, FromDIP(96));
    list_->InsertColumn(5, wxS("用户/用户组"), wxLIST_FORMAT_LEFT, FromDIP(90));

    list_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& ev) {
        const int col = ev.GetColumn();
        if (col < 0 || col > 3) return;
        if (sort_column_ == col) sort_ascending_ = !sort_ascending_;
        else { sort_column_ = col; sort_ascending_ = true; }
        const wxString names[4] = {wxS("文件名"), wxS("大小"), wxS("类型"), wxS("修改时间")};
        for (int i = 0; i < 4; ++i) {
            wxListItem item;
            item.SetMask(wxLIST_MASK_TEXT);
            wxString label = names[i];
            if (i == sort_column_) label += (sort_ascending_ ? wxS(" ▲") : wxS(" ▼"));
            item.SetText(label);
            list_->SetColumn(i, item);
        }
        RebuildList();
    });

    list_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) {
        if (const auto* entry = Selected()) {
            if (entry->directory) Browse(entry->name == ".." ? RemoteParent(directory_) : JoinRemotePath(directory_, entry->name));
            else if (entry->regular) Download();
        }
    });
    list_->Bind(wxEVT_CONTEXT_MENU, &FileBrowserPanel::ContextMenu, this);
    actions_.push_back(list_);

    split->SplitVertically(dir_tree_, list_, FromDIP(205));
    root_layout->Add(split, 1, wxEXPAND);

    SetSizer(root_layout);
    cancel_->Disable();
    for (auto* action : actions_) action->Disable();
}

void FileBrowserPanel::Error(const std::exception& error) {
    status_->SetLabel(wxString::FromUTF8(error.what()));
    status_->SetForegroundColour(theme::AccentRed());
    status_->SetToolTip(status_->GetLabel());
}

void FileBrowserPanel::Watch(const std::string& id) {
    watching_ = id;
    status_->SetForegroundColour(theme::TextSecondary());
    status_->SetLabel(wxS("正在处理…"));
    progress_->SetValue(0);
}

std::shared_ptr<SftpClient> FileBrowserPanel::ActiveFiles() const {
    auto current = files_();
    if (current != client_) throw std::runtime_error("SSH 会话已重连，请等待文件列表刷新后再操作");
    return current;
}

void FileBrowserPanel::Browse(std::string path) {
    try {
        if (!connected_) throw std::runtime_error("请先连接 SSH");
        Watch(ActiveFiles()->Submit(FileOperation::List, RemoteBrowsePath(directory_, path)));
    } catch (const std::exception& error) {
        path_->ChangeValue(wxString::FromUTF8(directory_));
        Error(error);
    }
}

const RemoteFile* FileBrowserPanel::Selected() const {
    const auto selected = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    return selected >= 0 && static_cast<std::size_t>(selected) < entries_.size() ? &entries_[selected] : nullptr;
}

void FileBrowserPanel::ShowHistoryMenu(wxWindow* anchor) {
    wxMenu menu;
    if (history_.empty()) {
        auto* item = menu.Append(wxID_ANY, wxS("暂无浏览历史"));
        item->Enable(false);
    } else {
        int id = 1000;
        for (const auto& dir : history_) {
            menu.Append(id, wxString::FromUTF8(dir));
            menu.Bind(wxEVT_MENU, [this, dir](wxCommandEvent&) { Browse(dir); }, id);
            ++id;
        }
    }
    anchor->PopupMenu(&menu, 0, anchor->GetSize().y);
}

void FileBrowserPanel::Upload() {
    if (!connected_) return;
    wxFileDialog choose(this, wxS("选择上传文件"), {}, {}, wxS("所有文件 (*.*)|*.*"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (choose.ShowModal() != wxID_OK) return;
    try {
        const auto name = choose.GetFilename().ToStdString(wxConvUTF8);
        const auto target = JoinRemotePath(directory_, name);
        const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.name == name; });
        bool overwrite = false;
        if (existing != entries_.end()) {
            if (!existing->regular) throw std::runtime_error("目标不是普通文件，不能覆盖");
            if (wxMessageBox(wxS("覆盖远程同名文件？\n") + wxString::FromUTF8(target), wxS("确认上传覆盖"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
            overwrite = true;
        }
        Watch(ActiveFiles()->Submit(FileOperation::Upload, target, std::filesystem::path(choose.GetPath().ToStdWstring()), overwrite));
    } catch (const std::exception& error) { Error(error); }
}

void FileBrowserPanel::UploadDirectory() {
    if (!connected_) return;
    wxDirDialog choose(this, wxS("选择要上传的本地目录"), wxEmptyString, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
    if (choose.ShowModal() != wxID_OK) return;
    try {
        const auto local = std::filesystem::path(choose.GetPath().ToStdWstring());
        const auto leaf_w = local.filename();
        if (leaf_w.empty()) throw std::runtime_error("不能直接上传磁盘根目录，请选择具体文件夹");
        const auto name = wxString(leaf_w.wstring()).ToStdString(wxConvUTF8);
        const auto target = JoinRemotePath(directory_, name);
        const auto existing = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.name == name; });
        bool overwrite = false;
        if (existing != entries_.end()) {
            if (!existing->directory) throw std::runtime_error("远程已存在同名非目录项，无法上传目录");
            if (wxMessageBox(wxS("远程已存在同名目录，是否合并并覆盖其中的同名文件？\n") + wxString::FromUTF8(target),
                    wxS("确认目录上传覆盖"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
            overwrite = true;
        }
        Watch(ActiveFiles()->Submit(FileOperation::UploadDirectory, target, local, overwrite));
    } catch (const std::exception& error) { Error(error); }
}

void FileBrowserPanel::Download() {
    const auto* entry = Selected(); if (!connected_ || !entry) return;
    try {
        if (entry->directory) {
            if (entry->name == "..") throw std::runtime_error("请选择具体目录后再下载");
            const auto remote = JoinRemotePath(directory_, entry->name);
            wxDirDialog choose(this, wxS("选择本地保存位置（将在此处创建目录 “") + wxString::FromUTF8(entry->name) + wxS("”）"),
                wxEmptyString, wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (choose.ShowModal() != wxID_OK) return;
            auto safe_name = wxString::FromUTF8(entry->name);
            if (safe_name.find_first_of(wxS("<>:\"/\\|?*")) != wxString::npos) {
                throw std::runtime_error("远程目录名包含 Windows 不支持的字符");
            }
            const auto dest = std::filesystem::path(choose.GetPath().ToStdWstring()) / safe_name.ToStdWstring();
            bool overwrite = false;
            if (std::filesystem::exists(dest)) {
                if (!std::filesystem::is_directory(dest)) throw std::runtime_error("本机目标路径已存在同名普通文件，无法下载目录");
                if (wxMessageBox(wxS("本机已存在同名目录，是否覆盖其中的同名文件？\n") + wxString(dest.wstring()),
                        wxS("确认目录下载覆盖"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
                overwrite = true;
            }
            Watch(ActiveFiles()->Submit(FileOperation::DownloadDirectory, remote, dest, overwrite));
            return;
        }
        if (!entry->regular) throw std::runtime_error("仅支持下载普通文件或目录，不支持下载符号链接及特殊文件");
        const auto remote = JoinRemotePath(directory_, entry->name);
        auto name = wxString::FromUTF8(entry->name);
        if (name.find_first_of(wxS("<>:\"/\\|?*")) != wxString::npos) name = wxS("download.bin");
        wxFileDialog choose(this, wxS("保存下载文件"), {}, name, wxS("所有文件 (*.*)|*.*"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (choose.ShowModal() != wxID_OK) return;
        const auto local = std::filesystem::path(choose.GetPath().ToStdWstring());
        Watch(ActiveFiles()->Submit(FileOperation::Download, remote, local, std::filesystem::exists(local)));
    } catch (const std::exception& error) { Error(error); }
}

void FileBrowserPanel::ContextMenu(wxContextMenuEvent& event) {
    try {
        if (event.GetPosition() != wxDefaultPosition) {
            int flags = 0;
            const auto row = list_->HitTest(list_->ScreenToClient(event.GetPosition()), flags);
            const auto previous = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
            if (previous >= 0) list_->SetItemState(previous, 0, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
            if (row >= 0) list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        }
        const auto* entry = Selected();
        const bool can_download_dir = entry && entry->directory && entry->name != "..";
        const bool can_download_file = entry && entry->regular;
        const auto target_dir = entry && entry->directory ? (entry->name == ".." ? RemoteParent(directory_) : JoinRemotePath(directory_, entry->name)) : directory_;
        const auto full_path = entry && entry->name != ".." ? JoinRemotePath(directory_, entry->name) : directory_;

        enum { IdUploadDir = wxID_HIGHEST + 501 };
        wxMenu menu;
        menu.Append(wxID_OPEN, wxS("上传文件到当前目录…"));
        menu.Append(IdUploadDir, wxS("上传目录到当前目录…"));
        menu.Append(wxID_SAVEAS, can_download_dir ? wxS("下载所选目录…") : wxS("下载所选文件…"));
        menu.AppendSeparator();
        menu.Append(wxID_COPY, wxS("复制远程完整路径"));
        menu.Append(wxID_FORWARD, entry && entry->directory ? wxS("在终端 cd 到所选目录") : wxS("在终端 cd 到当前目录"));
        menu.Enable(wxID_OPEN, connected_ && watching_.empty());
        menu.Enable(IdUploadDir, connected_ && watching_.empty());
        menu.Enable(wxID_SAVEAS, connected_ && watching_.empty() && (can_download_file || can_download_dir));
        menu.Enable(wxID_COPY, connected_ && full_path.starts_with('/'));
        menu.Enable(wxID_FORWARD, connected_ && target_dir.starts_with('/'));
        menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { Upload(); }, wxID_OPEN);
        menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { UploadDirectory(); }, IdUploadDir);
        menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { Download(); }, wxID_SAVEAS);
        menu.Bind(wxEVT_MENU, [full_path](wxCommandEvent&) {
            if (wxTheClipboard->Open()) {
                wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(full_path)));
                wxTheClipboard->Close();
            }
        }, wxID_COPY);
        menu.Bind(wxEVT_MENU, [this, target_dir](wxCommandEvent&) { EnterDirectory(target_dir); }, wxID_FORWARD);
        list_->PopupMenu(&menu);
    } catch (const std::exception& error) { Error(error); }
}

void FileBrowserPanel::EnterDirectory(std::string directory) {
    if (!connected_) return;
    try {
        const auto command = TerminalCdCommand(directory);
        ActiveFiles();
        if (!sender_(command)) throw std::runtime_error("SSH 已断开，目录命令未发送");
        status_->SetForegroundColour(theme::TextSecondary());
        status_->SetLabel(wxS("cd 已发送至终端"));
    } catch (const std::exception& error) { Error(error); }
}

wxTreeItemId FileBrowserPanel::EnsureTreePath(const std::string& path) {
    if (tree_nodes_.empty()) {
        const auto root = dir_tree_->AddRoot("/", 0, 0, new PathTreeData("/"));
        tree_nodes_["/"] = root;
    }
    if (path == "/" || path.empty() || !path.starts_with('/')) return tree_nodes_["/"];
    if (const auto found = tree_nodes_.find(path); found != tree_nodes_.end()) return found->second;

    std::string cur;
    wxTreeItemId parent = tree_nodes_["/"];
    std::size_t pos = 1;
    while (pos < path.size()) {
        const auto slash = path.find('/', pos);
        const auto seg = slash == std::string::npos ? path.substr(pos) : path.substr(pos, slash - pos);
        if (!seg.empty()) {
            cur += "/" + seg;
            auto it = tree_nodes_.find(cur);
            if (it == tree_nodes_.end()) {
                const auto node = dir_tree_->AppendItem(parent, wxString::FromUTF8(seg), 0, 0, new PathTreeData(cur));
                tree_nodes_[cur] = node;
                parent = node;
            } else {
                parent = it->second;
            }
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return parent;
}

void FileBrowserPanel::SyncDirectoryTree(const std::string& path, const std::vector<RemoteFile>& items) {
    syncing_tree_ = true;
    struct Guard { bool& flag; ~Guard() { flag = false; } } guard{syncing_tree_};

    dir_tree_->Freeze();
    const auto node = EnsureTreePath(path);
    for (const auto& entry : items) {
        if (!entry.directory || entry.name == "." || entry.name == "..") continue;
        try {
            const auto child_path = JoinRemotePath(path, entry.name);
            if (!tree_nodes_.contains(child_path)) {
                tree_nodes_[child_path] = dir_tree_->AppendItem(node, wxString::FromUTF8(entry.name), 0, 0, new PathTreeData(child_path));
            }
        } catch (...) {
        }
    }
    dir_tree_->SortChildren(node);
    dir_tree_->Expand(tree_nodes_["/"]);
    dir_tree_->Expand(node);
    dir_tree_->SelectItem(node);
    dir_tree_->EnsureVisible(node);
    dir_tree_->Thaw();
}

void FileBrowserPanel::RebuildList() {
    auto sorted = raw_entries_;
    std::sort(sorted.begin(), sorted.end(), [this](const RemoteFile& a, const RemoteFile& b) {
        if (a.directory != b.directory) return a.directory > b.directory;
        int cmp = 0;
        switch (sort_column_) {
            case 1: cmp = (a.size < b.size) ? -1 : (a.size > b.size ? 1 : 0); break;
            case 2: cmp = DescribeFileType(a).CmpNoCase(DescribeFileType(b)); break;
            case 3: cmp = (a.modified < b.modified) ? -1 : (a.modified > b.modified ? 1 : 0); break;
            default: cmp = a.name.compare(b.name); break;
        }
        if (cmp == 0) cmp = a.name.compare(b.name);
        return sort_ascending_ ? (cmp < 0) : (cmp > 0);
    });

    entries_.clear();
    if (directory_ != "/" && directory_ != ".") {
        entries_.push_back(RemoteFile{"..", true});
    }
    entries_.insert(entries_.end(), sorted.begin(), sorted.end());

    list_->Freeze();
    list_->DeleteAllItems();
    for (std::size_t idx = 0; idx < entries_.size(); ++idx) {
        const auto& entry = entries_[idx];
        const int img = entry.directory ? 0 : entry.symlink ? 3 : IsCodeLikeExtension(entry.name) ? 2 : 1;
        const auto row = list_->InsertItem(static_cast<long>(idx), wxString::FromUTF8(entry.name), img);
        if (idx % 2 == 1) list_->SetItemBackgroundColour(row, theme::SurfaceAltBg());
        if (entry.name == "..") {
            list_->SetItem(row, 2, wxS("上级目录"));
            continue;
        }
        if (entry.regular) {
            list_->SetItem(row, 1, wxString::FromUTF8(FormatHumanBytes(entry.size)));
        }
        list_->SetItem(row, 2, DescribeFileType(entry));
        list_->SetItem(row, 3, FormatModifiedTime(entry.modified));
        list_->SetItem(row, 4, wxString::FromUTF8(FormatUnixPermissions(entry.permissions, entry.directory, entry.symlink)));
        list_->SetItem(row, 5, DescribeOwner(entry));
    }
    list_->Thaw();
}

void FileBrowserPanel::ShowFiles(const FileSnapshot& snapshot) {
    directory_ = snapshot.remote_path;
    raw_entries_ = snapshot.entries;
    path_->ChangeValue(wxString::FromUTF8(directory_));

    if (directory_.starts_with('/')) {
        std::erase(history_, directory_);
        history_.push_front(directory_);
        while (history_.size() > 20) history_.pop_back();
    }

    SyncDirectoryTree(directory_, raw_entries_);
    RebuildList();

    status_->SetForegroundColour(theme::TextSecondary());
    status_->SetLabel(wxString::Format(wxS("%zu 项%s"), snapshot.entries.size(),
        snapshot.truncated ? wxS("（已截断）") : wxS("")));
    status_->SetToolTip(status_->GetLabel());
}

void FileBrowserPanel::Poll(bool connected) {
    connected_ = connected;
    try {
        if (connected && IsShownOnScreen()) {
            auto current = files_();
            if (current != client_) {
                client_ = std::move(current);
                watching_.clear();
                directory_ = ".";
                raw_entries_.clear();
                entries_.clear();
                tree_nodes_.clear();
                dir_tree_->DeleteAllItems();
                list_->DeleteAllItems();
                Browse(".");
            }
        }
        if (client_ && !watching_.empty()) {
            const auto snapshot = client_->Snapshot(watching_);
            if (snapshot.state != "running") {
                watching_.clear();
                progress_->SetValue(snapshot.state == "succeeded" ? 100 : 0);
                if (snapshot.state == "succeeded" && snapshot.operation == FileOperation::List) {
                    ShowFiles(snapshot);
                } else if (snapshot.state == "succeeded") {
                    status_->SetForegroundColour(theme::AccentGreen());
                    status_->SetLabel(wxS("传输完成"));
                    if (connected && (snapshot.operation == FileOperation::Upload || snapshot.operation == FileOperation::UploadDirectory)) Browse(directory_);
                } else {
                    status_->SetForegroundColour(theme::AccentRed());
                    status_->SetLabel(wxString::FromUTF8(snapshot.state == "cancelled" ? "文件任务已取消" : snapshot.error));
                    status_->SetToolTip(status_->GetLabel());
                }
            } else {
                if (snapshot.total) progress_->SetValue(static_cast<int>(std::min(100.0, snapshot.bytes * 100.0 / snapshot.total)));
                status_->SetForegroundColour(theme::AccentBlue());
                status_->SetLabel(wxString::Format(wxS("传输中：%s / %s"),
                    wxString::FromUTF8(FormatHumanBytes(snapshot.bytes)),
                    wxString::FromUTF8(FormatHumanBytes(snapshot.total))));
            }
        }
    } catch (const std::exception& error) { Error(error); }
    const bool busy = !watching_.empty();
    for (auto* action : actions_) action->Enable(connected && !busy);
    cancel_->Enable(busy);
    if (!connected && !busy) {
        status_->SetForegroundColour(theme::TextSecondary());
        status_->SetLabel(wxS("SSH 未连接"));
    }
}
}
