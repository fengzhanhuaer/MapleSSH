#pragma once
#include "sftp_client.hpp"
#include <wx/wx.h>
#include <wx/listctrl.h>
#include <wx/treectrl.h>
#include <deque>
#include <functional>
#include <map>

namespace maple {
class FileBrowserPanel final : public wxPanel {
public:
    FileBrowserPanel(wxWindow* parent, std::function<std::shared_ptr<SftpClient>()> files,
        std::function<bool(std::string)> sender, std::function<void()> hide = {});
    void Poll(bool connected);
private:
    void Browse(std::string path);
    void Upload();
    void UploadDirectory();
    void Download();
    void EnterDirectory(std::string directory);
    void ContextMenu(wxContextMenuEvent& event);
    void ShowHistoryMenu(wxWindow* anchor);
    void Watch(const std::string& id);
    void ShowFiles(const FileSnapshot& snapshot);
    void RebuildList();
    void SyncDirectoryTree(const std::string& path, const std::vector<RemoteFile>& items);
    wxTreeItemId EnsureTreePath(const std::string& path);
    std::shared_ptr<SftpClient> ActiveFiles() const;
    const RemoteFile* Selected() const;
    void Error(const std::exception& error);

    std::function<std::shared_ptr<SftpClient>()> files_;
    std::function<bool(std::string)> sender_;
    std::shared_ptr<SftpClient> client_;
    wxTextCtrl* path_ = nullptr;
    wxTreeCtrl* dir_tree_ = nullptr;
    wxListCtrl* list_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxGauge* progress_ = nullptr;
    wxButton* cancel_ = nullptr;
    std::vector<wxWindow*> actions_;
    std::vector<RemoteFile> raw_entries_;
    std::vector<RemoteFile> entries_;
    std::deque<std::string> history_;
    std::map<std::string, wxTreeItemId> tree_nodes_;
    std::string directory_ = ".";
    std::string watching_;
    int sort_column_ = 0;
    bool sort_ascending_ = true;
    bool connected_ = false;
    bool syncing_tree_ = false;
};
}
