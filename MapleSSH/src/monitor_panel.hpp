#pragma once
#include "monitor_client.hpp"
#include <wx/wx.h>
#include <wx/choice.h>
#include <wx/listctrl.h>
#include <wx/scrolwin.h>
#include <functional>
#include <memory>

namespace maple {

class TelemetryCanvas;
class FilesystemCanvas;

class SystemMonitorPanel final : public wxPanel {
public:
    SystemMonitorPanel(wxWindow* parent, std::string host_address,
        std::function<std::shared_ptr<MonitorClient>()> monitor_getter);
    void Poll(bool connected);
private:
    void RebuildProcessList();
    void UpdateProcessHeaders();

    std::string host_address_;
    std::function<std::shared_ptr<MonitorClient>()> monitor_getter_;
    std::shared_ptr<MonitorClient> client_;
    wxStaticText* summary_ = nullptr;
    wxButton* pause_btn_ = nullptr;
    wxChoice* interval_choice_ = nullptr;
    TelemetryCanvas* telemetry_ = nullptr;
    FilesystemCanvas* filesystems_ = nullptr;
    wxListCtrl* proc_list_ = nullptr;
    std::vector<ProcessInfo> processes_;
    int proc_sort_col_ = 1;
    bool proc_sort_asc_ = false;
    std::uint64_t last_seq_ = 0;
    std::string last_error_;
    bool last_connected_ = false;
};

class DockerMonitorPanel final : public wxPanel {
public:
    DockerMonitorPanel(wxWindow* parent,
        std::function<std::shared_ptr<MonitorClient>()> monitor_getter,
        std::function<bool(std::string)> terminal_sender);
    void Poll(bool connected, bool tab_selected);
private:
    void ContextMenu(wxContextMenuEvent& event);
    void RebuildContainerList();
    void UpdateContainerHeaders();
    const DockerContainerInfo* SelectedContainer() const;

    std::function<std::shared_ptr<MonitorClient>()> monitor_getter_;
    std::function<bool(std::string)> terminal_sender_;
    std::shared_ptr<MonitorClient> client_;
    wxStaticText* status_ = nullptr;
    wxButton* refresh_btn_ = nullptr;
    wxListCtrl* list_ = nullptr;
    std::vector<DockerContainerInfo> containers_;
    int sort_col_ = 0;
    bool sort_asc_ = true;
    std::uint64_t last_seq_ = 0;
    DockerState last_state_ = DockerState::Unknown;
    bool last_connected_ = false;
};

} // namespace maple
