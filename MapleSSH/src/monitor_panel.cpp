#include "monitor_panel.hpp"
#include "ui_theme.hpp"
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/imaglist.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace maple {
namespace {

wxColour LoadColor(double pct) {
    if (pct >= 85.0) return theme::AccentRed();
    if (pct >= 65.0) return theme::AccentAmber();
    return theme::AccentGreen();
}

std::string PosixShellQuote(std::string_view token) {
    std::string out = "'";
    for (char c : token) {
        if (c == '\'') out += "'\"'\"'";
        else if (static_cast<unsigned char>(c) >= 32 && c != 127) out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

void DrawProgressBar(wxGraphicsContext& gc, double x, double y, double w, double h, double pct, const wxColour& fill) {
    const double r = h * 0.45;
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(gc.CreateBrush(wxBrush(wxColour(226, 232, 240))));
    gc.DrawRoundedRectangle(x, y, w, h, r);
    const double clamped = std::clamp(pct, 0.0, 100.0);
    if (clamped > 0.4) {
        const double fw = std::max(h, w * clamped / 100.0);
        gc.SetBrush(gc.CreateBrush(wxBrush(fill)));
        gc.DrawRoundedRectangle(x, y, std::min(w, fw), h, r);
    }
}

void DrawAreaSparkline(wxGraphicsContext& gc, double x, double y, double w, double h,
    const std::deque<double>& values, double max_val, const wxColour& stroke_col, const wxColour& fill_rgba) {
    gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(wxColour(226, 232, 240)).Width(1.0)));
    gc.SetBrush(gc.CreateBrush(wxBrush(wxColour(248, 250, 252))));
    gc.DrawRoundedRectangle(x, y, w, h, 4.0);
    // Subtle horizontal gridline
    gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(wxColour(235, 240, 246)).Width(1.0)));
    gc.StrokeLine(x + 2, y + h * 0.5, x + w - 2, y + h * 0.5);

    if (values.empty() || max_val <= 0.0) return;
    const std::size_t n = values.size();
    constexpr std::size_t slots = 60;
    const double step = (w - 4.0) / static_cast<double>(slots - 1);
    const std::size_t start_slot = n < slots ? (slots - n) : 0;

    auto area = gc.CreatePath();
    auto line = gc.CreatePath();
    double first_px = x + 2.0 + static_cast<double>(start_slot) * step;
    double last_px = first_px;

    for (std::size_t i = 0; i < n; ++i) {
        const double px = x + 2.0 + static_cast<double>(start_slot + i) * step;
        const double norm = std::clamp(values[i] / max_val, 0.0, 1.0);
        const double py = y + h - 2.0 - norm * (h - 5.0);
        if (i == 0) {
            line.MoveToPoint(px, py);
            area.MoveToPoint(px, y + h - 2.0);
            area.AddLineToPoint(px, py);
        } else {
            line.AddLineToPoint(px, py);
            area.AddLineToPoint(px, py);
        }
        last_px = px;
    }
    area.AddLineToPoint(last_px, y + h - 2.0);
    area.CloseSubpath();

    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(gc.CreateBrush(wxBrush(fill_rgba)));
    gc.FillPath(area);

    gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(stroke_col).Width(1.6)));
    gc.StrokePath(line);
}

} // namespace

class TelemetryCanvas final : public wxPanel {
public:
    explicit TelemetryCanvas(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(FromDIP(wxSize(280, 190)));
        Bind(wxEVT_PAINT, &TelemetryCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { Refresh(false); ev.Skip(); });
    }

    void UpdateSnapshot(const MonitorSnapshot& snap) {
        snap_ = snap;
        Refresh(false);
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(theme::ChromeBg()));
        dc.Clear();

        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);

        const auto sz = GetClientSize();
        const double pad = FromDIP(10);
        const double cw = std::max(40.0, static_cast<double>(sz.x) - 4.0);
        const double ch = std::max(40.0, static_cast<double>(sz.y) - 4.0);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(theme::BorderColor()).Width(1.0)));
        gc->SetBrush(gc->CreateBrush(wxBrush(theme::SurfaceBg())));
        gc->DrawRoundedRectangle(2.0, 2.0, cw, ch, FromDIP(6));

        wxFont title_font(wxFontInfo(9).FaceName("Microsoft YaHei UI").Bold());
        wxFont body_font(wxFontInfo(8).FaceName("Microsoft YaHei UI"));
        dc.SetFont(body_font);

        if (!snap_.has_data) {
            gc->SetFont(body_font, theme::TextSecondary());
            const wxString msg = snap_.error.empty() ? wxString(wxS("等待 SSH 连接并采集实时性能指标…")) : wxString::FromUTF8(snap_.error);
            gc->DrawText(msg, pad + 4, ch * 0.45);
            return;
        }

        double y = pad;
        const double inner_w = cw - pad * 2.0 + 4.0;
        const double bar_h = FromDIP(8);
        const double spark_h = std::max<double>(FromDIP(26), (ch - FromDIP(128)) / 3.0);

        // 1. CPU
        gc->SetFont(title_font, theme::TextPrimary());
        const wxString cpu_left = snap_.cpu_cores > 0
            ? wxString::Format(wxS("CPU (%u 核)"), snap_.cpu_cores) : wxString(wxS("CPU"));
        gc->DrawText(cpu_left, pad, y);
        const wxString cpu_right = wxString::Format("%.1f%%", snap_.cpu_percent);
        double tw = 0, th = 0;
        gc->GetTextExtent(cpu_right, &tw, &th);
        gc->SetFont(title_font, LoadColor(snap_.cpu_percent));
        gc->DrawText(cpu_right, pad + inner_w - tw, y);
        y += th + FromDIP(3);
        DrawProgressBar(*gc, pad, y, inner_w, bar_h, snap_.cpu_percent, LoadColor(snap_.cpu_percent));
        y += bar_h + FromDIP(4);
        DrawAreaSparkline(*gc, pad, y, inner_w, spark_h, snap_.cpu_history, 100.0,
            theme::AccentGreen(), wxColour(16, 185, 129, 38));
        y += spark_h + FromDIP(7);

        // 2. RAM + Swap
        gc->SetFont(title_font, theme::TextPrimary());
        gc->DrawText(wxS("内存 (RAM)"), pad, y);
        const wxString mem_right = wxString::Format("%s / %s (%.0f%%)",
            wxString::FromUTF8(FormatHumanBytes(snap_.mem_used_bytes)),
            wxString::FromUTF8(FormatHumanBytes(snap_.mem_total_bytes)),
            snap_.mem_percent);
        gc->SetFont(body_font, theme::TextSecondary());
        gc->GetTextExtent(mem_right, &tw, &th);
        gc->DrawText(mem_right, pad + inner_w - tw, y + 1);
        y += th + FromDIP(3);
        DrawProgressBar(*gc, pad, y, inner_w, bar_h, snap_.mem_percent,
            snap_.mem_percent >= 85.0 ? theme::AccentRed() : theme::AccentAmber());
        y += bar_h + FromDIP(4);

        if (snap_.swap_total_bytes > 0) {
            gc->SetFont(body_font, theme::TextSecondary());
            const wxString sw_txt = wxString::Format(wxS("交换 (Swap): %s / %s (%.0f%%)"),
                wxString::FromUTF8(FormatHumanBytes(snap_.swap_used_bytes)),
                wxString::FromUTF8(FormatHumanBytes(snap_.swap_total_bytes)),
                snap_.swap_percent);
            gc->DrawText(sw_txt, pad, y);
            y += th + FromDIP(3);
        }

        // 3. Network Traffic (FinalShell sparkline)
        gc->SetFont(title_font, theme::TextPrimary());
        const wxString net_title = snap_.primary_interface.empty()
            ? wxString(wxS("网络速率"))
            : wxS("网络 (") + wxString::FromUTF8(snap_.primary_interface) + wxS(")");
        gc->DrawText(net_title, pad, y);

        const wxString rates = wxString::Format(wxS("↑ %s   ↓ %s"),
            wxString::FromUTF8(FormatByteRate(snap_.net_tx_bytes_per_sec)),
            wxString::FromUTF8(FormatByteRate(snap_.net_rx_bytes_per_sec)));
        gc->SetFont(body_font, theme::AccentBlue());
        gc->GetTextExtent(rates, &tw, &th);
        gc->DrawText(rates, pad + inner_w - tw, y + 1);
        y += th + FromDIP(4);

        const double rem_h = std::max<double>(FromDIP(24), ch - y - FromDIP(8));
        double peak = 10240.0; // min 10 KB/s scale so idle noise stays flat
        for (double v : snap_.rx_history) peak = std::max(peak, v * 1.15);
        for (double v : snap_.tx_history) peak = std::max(peak, v * 1.15);
        DrawAreaSparkline(*gc, pad, y, inner_w, rem_h, snap_.rx_history, peak,
            theme::AccentBlue(), wxColour(37, 99, 235, 36));
        // Overlay TX line in warm amber like FinalShell
        if (snap_.tx_history.size() >= 2) {
            constexpr std::size_t slots = 60;
            const std::size_t n = snap_.tx_history.size();
            const std::size_t start_slot = n < slots ? (slots - n) : 0;
            const double step = (inner_w - 4.0) / static_cast<double>(slots - 1);
            auto tx_path = gc->CreatePath();
            for (std::size_t i = 0; i < n; ++i) {
                const double px = pad + 2.0 + static_cast<double>(start_slot + i) * step;
                const double py = y + rem_h - 2.0 - std::clamp(snap_.tx_history[i] / peak, 0.0, 1.0) * (rem_h - 5.0);
                if (i == 0) tx_path.MoveToPoint(px, py);
                else tx_path.AddLineToPoint(px, py);
            }
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(theme::AccentAmber()).Width(1.4)));
            gc->StrokePath(tx_path);
        }
    }

    MonitorSnapshot snap_;
};

class FilesystemCanvas final : public wxScrolledWindow {
public:
    explicit FilesystemCanvas(wxWindow* parent)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_NONE) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, FromDIP(14));
        SetMinSize(FromDIP(wxSize(240, 190)));
        Bind(wxEVT_PAINT, &FilesystemCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { Refresh(false); ev.Skip(); });
    }

    void UpdateMounts(const std::vector<MountInfo>& mounts, bool has_data) {
        mounts_ = mounts;
        has_data_ = has_data;
        const int row_h = FromDIP(42);
        const int total_h = FromDIP(34) + static_cast<int>(mounts_.size()) * row_h + FromDIP(8);
        SetVirtualSize(-1, std::max(FromDIP(100), total_h));
        Refresh(false);
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        dc.SetBackground(wxBrush(theme::ChromeBg()));
        dc.Clear();

        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);

        const auto client = GetClientSize();
        int vx = 0, vy = 0;
        GetVirtualSize(&vx, &vy);
        const double cw = std::max(40.0, static_cast<double>(client.x) - 4.0);
        const double ch = std::max<double>(client.y - 4.0, vy - 4.0);

        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(theme::BorderColor()).Width(1.0)));
        gc->SetBrush(gc->CreateBrush(wxBrush(theme::SurfaceBg())));
        gc->DrawRoundedRectangle(2.0, 2.0, cw, ch, FromDIP(6));

        wxFont title_font(wxFontInfo(9).FaceName("Microsoft YaHei UI").Bold());
        wxFont item_font(wxFontInfo(8).FaceName("Microsoft YaHei UI").Bold());
        wxFont sub_font(wxFontInfo(8).FaceName("Microsoft YaHei UI"));

        const double pad = FromDIP(10);
        const double inner_w = cw - pad * 2.0 + 4.0;
        gc->SetFont(title_font, theme::TextPrimary());
        gc->DrawText(wxS("文件系统与磁盘挂载"), pad, pad);

        if (!has_data_ || mounts_.empty()) {
            gc->SetFont(sub_font, theme::TextSecondary());
            gc->DrawText(has_data_ ? wxS("未检测到块设备挂载") : wxS("连接后显示远程磁盘容量"), pad, pad + FromDIP(28));
            return;
        }

        double y = pad + FromDIP(24);
        for (const auto& m : mounts_) {
            gc->SetFont(item_font, theme::TextPrimary());
            const wxString left = wxString::FromUTF8(m.mount_point) + wxS("  ") + wxString::FromUTF8("(" + m.filesystem + ")");
            const wxString right = wxString::Format("%s / %s (%.0f%%)",
                wxString::FromUTF8(FormatHumanBytes(m.used_bytes)),
                wxString::FromUTF8(FormatHumanBytes(m.total_bytes)),
                m.used_percent);
            double rw = 0, rh = 0;
            gc->SetFont(sub_font, theme::TextSecondary());
            gc->GetTextExtent(right, &rw, &rh);
            gc->DrawText(right, pad + inner_w - rw, y + 1);

            dc.SetFont(item_font);
            const wxString clipped_left = wxControl::Ellipsize(left, dc, wxELLIPSIZE_MIDDLE, std::max(40, static_cast<int>(inner_w - rw - FromDIP(8))));
            gc->SetFont(item_font, theme::TextPrimary());
            gc->DrawText(clipped_left, pad, y);

            const wxColour bar_col = m.used_percent >= 90.0 ? theme::AccentRed()
                                   : m.used_percent >= 75.0 ? theme::AccentAmber()
                                   : theme::AccentBlue();
            DrawProgressBar(*gc, pad, y + rh + FromDIP(4), inner_w, FromDIP(7), m.used_percent, bar_col);
            y += FromDIP(40);
        }
    }

    std::vector<MountInfo> mounts_;
    bool has_data_ = false;
};

SystemMonitorPanel::SystemMonitorPanel(wxWindow* parent, std::string host_address,
    std::function<std::shared_ptr<MonitorClient>()> monitor_getter)
    : wxPanel(parent), host_address_(std::move(host_address)), monitor_getter_(std::move(monitor_getter)) {
    SetBackgroundColour(theme::ChromeBg());
    SetForegroundColour(theme::TextPrimary());

    auto* root = new wxBoxSizer(wxVERTICAL);

    // Top control strip
    auto* header = new wxBoxSizer(wxHORIZONTAL);
    summary_ = new wxStaticText(this, wxID_ANY,
        wxS("主机 IP: ") + wxString::FromUTF8(host_address_) + wxS("  ·  等待连接后自动采集系统状态"),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    summary_->SetForegroundColour(theme::TextPrimary());
    header->Add(summary_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));

    auto* copy_ip = new wxButton(this, wxID_ANY, wxS("复制 IP"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    copy_ip->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(host_address_)));
            wxTheClipboard->Close();
        }
    });
    header->Add(copy_ip, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

    header->Add(new wxStaticText(this, wxID_ANY, wxS("频率:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    interval_choice_ = new wxChoice(this, wxID_ANY);
    interval_choice_->Append(wxS("2 秒"));
    interval_choice_->Append(wxS("3 秒"));
    interval_choice_->Append(wxS("5 秒"));
    interval_choice_->Append(wxS("10 秒"));
    interval_choice_->SetSelection(1);
    interval_choice_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        constexpr int ms_table[] = {2000, 3000, 5000, 10000};
        const int sel = std::clamp(interval_choice_->GetSelection(), 0, 3);
        if (client_) client_->SetIntervalMs(ms_table[sel]);
    });
    header->Add(interval_choice_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

    pause_btn_ = new wxButton(this, wxID_ANY, wxS("暂停"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    pause_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (!client_) return;
        const bool next = !client_->IsPaused();
        client_->SetPaused(next);
        pause_btn_->SetLabel(next ? wxS("继续") : wxS("暂停"));
    });
    header->Add(pause_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));

    auto* refresh_btn = new wxButton(this, wxID_ANY, wxS("刷新"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    refresh_btn->SetBitmap(theme::IconBundle(theme::UiIcon::Refresh, 14));
    refresh_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (client_) client_->RequestRefresh(false);
    });
    header->Add(refresh_btn, 0, wxALIGN_CENTER_VERTICAL);

    root->Add(header, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(8));

    // 3-Column body: Telemetry (CPU/RAM/Net) | Filesystem Mounts | Top Processes
    auto* grid = new wxBoxSizer(wxHORIZONTAL);
    telemetry_ = new TelemetryCanvas(this);
    filesystems_ = new FilesystemCanvas(this);

    auto* proc_card = new wxPanel(this, wxID_ANY);
    proc_card->SetBackgroundColour(theme::SurfaceBg());
    auto* proc_sizer = new wxBoxSizer(wxVERTICAL);
    auto* proc_title = new wxStaticText(proc_card, wxID_ANY, wxS("Top 活跃进程 (CPU / 内存)"));
    proc_title->SetFont(wxFont(wxFontInfo(9).FaceName("Microsoft YaHei UI").Bold()));
    proc_title->SetForegroundColour(theme::TextPrimary());
    proc_sizer->Add(proc_title, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(8));

    proc_list_ = new wxListCtrl(proc_card, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
    proc_list_->SetBackgroundColour(theme::SurfaceBg());
    proc_list_->SetTextColour(theme::TextPrimary());
    proc_list_->InsertColumn(0, "PID", wxLIST_FORMAT_LEFT, FromDIP(58));
    proc_list_->InsertColumn(1, wxS("CPU% ▼"), wxLIST_FORMAT_RIGHT, FromDIP(64));
    proc_list_->InsertColumn(2, wxS("内存"), wxLIST_FORMAT_RIGHT, FromDIP(76));
    proc_list_->InsertColumn(3, wxS("进程"), wxLIST_FORMAT_LEFT, FromDIP(135));
    proc_list_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& ev) {
        const int col = ev.GetColumn();
        if (col < 0 || col > 3) return;
        if (proc_sort_col_ == col) proc_sort_asc_ = !proc_sort_asc_;
        else {
            proc_sort_col_ = col;
            proc_sort_asc_ = (col == 0 || col == 3); // CPU% & 内存 default descending
        }
        UpdateProcessHeaders();
        RebuildProcessList();
    });
    proc_sizer->Add(proc_list_, 1, wxEXPAND | wxALL, FromDIP(4));
    proc_card->SetSizer(proc_sizer);

    grid->Add(telemetry_, 4, wxEXPAND | wxRIGHT, FromDIP(6));
    grid->Add(filesystems_, 3, wxEXPAND | wxRIGHT, FromDIP(6));
    grid->Add(proc_card, 3, wxEXPAND);

    root->Add(grid, 1, wxEXPAND | wxALL, FromDIP(6));
    SetSizer(root);
}

void SystemMonitorPanel::UpdateProcessHeaders() {
    const wxString titles[4] = {"PID", "CPU%", wxS("内存"), wxS("进程")};
    for (int i = 0; i < 4; ++i) {
        wxListItem item;
        item.SetMask(wxLIST_MASK_TEXT);
        wxString label = titles[i];
        if (i == proc_sort_col_) label += (proc_sort_asc_ ? wxS(" ▲") : wxS(" ▼"));
        item.SetText(label);
        proc_list_->SetColumn(i, item);
    }
}

void SystemMonitorPanel::RebuildProcessList() {
    auto sorted = processes_;
    std::sort(sorted.begin(), sorted.end(), [this](const ProcessInfo& a, const ProcessInfo& b) {
        int cmp = 0;
        switch (proc_sort_col_) {
            case 0: cmp = (a.pid < b.pid) ? -1 : (a.pid > b.pid ? 1 : 0); break;
            case 1:
                if (std::abs(a.cpu_percent - b.cpu_percent) > 1e-6) cmp = a.cpu_percent < b.cpu_percent ? -1 : 1;
                else cmp = (a.rss_bytes < b.rss_bytes) ? -1 : (a.rss_bytes > b.rss_bytes ? 1 : 0);
                break;
            case 2:
                if (a.rss_bytes != b.rss_bytes) cmp = a.rss_bytes < b.rss_bytes ? -1 : 1;
                else cmp = a.cpu_percent < b.cpu_percent ? -1 : (a.cpu_percent > b.cpu_percent ? 1 : 0);
                break;
            case 3: cmp = _stricmp(a.command.c_str(), b.command.c_str()); break;
            default: break;
        }
        if (cmp == 0) cmp = (a.pid < b.pid) ? -1 : (a.pid > b.pid ? 1 : 0);
        return proc_sort_asc_ ? (cmp < 0) : (cmp > 0);
    });

    proc_list_->Freeze();
    proc_list_->DeleteAllItems();
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto& p = sorted[i];
        const auto row = proc_list_->InsertItem(static_cast<long>(i), wxString::Format("%d", p.pid));
        if (i % 2 == 1) proc_list_->SetItemBackgroundColour(row, theme::SurfaceAltBg());
        proc_list_->SetItem(row, 1, wxString::Format("%.1f", p.cpu_percent));
        proc_list_->SetItem(row, 2, wxString::FromUTF8(FormatHumanBytes(p.rss_bytes)));
        proc_list_->SetItem(row, 3, wxString::FromUTF8(p.command));
    }
    proc_list_->Thaw();
}

void SystemMonitorPanel::Poll(bool connected) {
    if (!connected) {
        if (last_connected_) {
            last_connected_ = false;
            client_.reset();
            processes_.clear();
            proc_list_->DeleteAllItems();
            last_seq_ = 0;
            summary_->SetLabel(wxS("主机 IP: ") + wxString::FromUTF8(host_address_) + wxS("  ·  SSH 已断开"));
        }
        return;
    }
    last_connected_ = true;

    try {
        if (!client_ && IsShownOnScreen()) {
            client_ = monitor_getter_();
        }
        if (!client_) return;

        const auto snap = client_->Snapshot();
        if (snap.sample_seq == last_seq_ && snap.error == last_error_) return;
        last_seq_ = snap.sample_seq;
        last_error_ = snap.error;

        telemetry_->UpdateSnapshot(snap);
        filesystems_->UpdateMounts(snap.mounts, snap.has_data);

        if (snap.has_data) {
            wxString info = wxString::FromUTF8(snap.hostname.empty() ? host_address_ : (snap.hostname + " (" + host_address_ + ")"));
            info += wxS("  ·  运行 ") + wxString::FromUTF8(FormatUptime(snap.uptime_seconds));
            info += wxString::Format(wxS("  ·  负载 %.2f, %.2f, %.2f"), snap.load_1, snap.load_5, snap.load_15);
            if (!snap.os_kernel.empty()) info += wxS("  ·  ") + wxString::FromUTF8(snap.os_kernel);
            summary_->SetLabel(info);

            processes_ = snap.processes;
            RebuildProcessList();
        } else if (!snap.error.empty()) {
            summary_->SetLabel(wxS("监控提示：") + wxString::FromUTF8(snap.error));
        }
    } catch (const std::exception& e) {
        summary_->SetLabel(wxString::FromUTF8(e.what()));
    }
}

DockerMonitorPanel::DockerMonitorPanel(wxWindow* parent,
    std::function<std::shared_ptr<MonitorClient>()> monitor_getter,
    std::function<bool(std::string)> terminal_sender)
    : wxPanel(parent), monitor_getter_(std::move(monitor_getter)), terminal_sender_(std::move(terminal_sender)) {
    SetBackgroundColour(theme::SurfaceBg());
    SetForegroundColour(theme::TextPrimary());

    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* bar_panel = new wxPanel(this);
    bar_panel->SetBackgroundColour(theme::ChromeBg());
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    status_ = new wxStaticText(bar_panel, wxID_ANY, wxS("切换到此标签且 SSH 已连接时，自动采集远程 Docker 容器与实时资源占用"));
    status_->SetForegroundColour(theme::TextPrimary());
    bar->Add(status_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));

    refresh_btn_ = new wxButton(bar_panel, wxID_ANY, wxS("立即刷新"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    refresh_btn_->SetBitmap(theme::IconBundle(theme::UiIcon::Refresh, 14));
    refresh_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (client_) client_->RequestRefresh(true);
    });
    bar->Add(refresh_btn_, 0, wxALIGN_CENTER_VERTICAL);

    auto* bar_wrap = new wxBoxSizer(wxVERTICAL);
    bar_wrap->Add(bar, 0, wxEXPAND | wxALL, FromDIP(6));
    bar_panel->SetSizer(bar_wrap);
    root->Add(bar_panel, 0, wxEXPAND);

    auto* div = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, 1));
    div->SetBackgroundColour(theme::BorderColor());
    root->Add(div, 0, wxEXPAND);

    const int icon_px = FromDIP(16);
    auto* icons = new wxImageList(icon_px, icon_px, true);
    icons->Add(theme::RenderIcon(theme::UiIcon::DotGreen, icon_px)); // 0 running
    icons->Add(theme::RenderIcon(theme::UiIcon::DotGray, icon_px));  // 1 exited/stopped
    icons->Add(theme::RenderIcon(theme::UiIcon::DotAmber, icon_px)); // 2 restarting/paused

    list_ = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
    list_->SetBackgroundColour(theme::SurfaceBg());
    list_->SetTextColour(theme::TextPrimary());
    list_->AssignImageList(icons, wxIMAGE_LIST_SMALL);
    list_->InsertColumn(0, wxS("容器名称 ▲"), wxLIST_FORMAT_LEFT, FromDIP(165));
    list_->InsertColumn(1, wxS("状态"), wxLIST_FORMAT_LEFT, FromDIP(140));
    list_->InsertColumn(2, "CPU %", wxLIST_FORMAT_RIGHT, FromDIP(74));
    list_->InsertColumn(3, wxS("内存占用 / 限制"), wxLIST_FORMAT_LEFT, FromDIP(155));
    list_->InsertColumn(4, wxS("内存 %"), wxLIST_FORMAT_RIGHT, FromDIP(70));
    list_->InsertColumn(5, wxS("网络 I/O"), wxLIST_FORMAT_LEFT, FromDIP(135));
    list_->InsertColumn(6, wxS("镜像"), wxLIST_FORMAT_LEFT, FromDIP(175));
    list_->InsertColumn(7, wxS("端口映射"), wxLIST_FORMAT_LEFT, FromDIP(190));
    list_->InsertColumn(8, wxS("容器 ID"), wxLIST_FORMAT_LEFT, FromDIP(105));
    list_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& ev) {
        const int col = ev.GetColumn();
        if (col < 0 || col > 8) return;
        if (sort_col_ == col) sort_asc_ = !sort_asc_;
        else {
            sort_col_ = col;
            sort_asc_ = !(col == 2 || col == 3 || col == 4 || col == 5); // resource usage defaults descending
        }
        UpdateContainerHeaders();
        RebuildContainerList();
    });
    list_->Bind(wxEVT_CONTEXT_MENU, &DockerMonitorPanel::ContextMenu, this);
    root->Add(list_, 1, wxEXPAND);

    SetSizer(root);
    refresh_btn_->Disable();
}

void DockerMonitorPanel::UpdateContainerHeaders() {
    const wxString titles[9] = {
        wxS("容器名称"), wxS("状态"), "CPU %", wxS("内存占用 / 限制"),
        wxS("内存 %"), wxS("网络 I/O"), wxS("镜像"), wxS("端口映射"), wxS("容器 ID")
    };
    for (int i = 0; i < 9; ++i) {
        wxListItem item;
        item.SetMask(wxLIST_MASK_TEXT);
        wxString label = titles[i];
        if (i == sort_col_) label += (sort_asc_ ? wxS(" ▲") : wxS(" ▼"));
        item.SetText(label);
        list_->SetColumn(i, item);
    }
}

void DockerMonitorPanel::RebuildContainerList() {
    auto parse_number = [](const std::string& s) -> double {
        char* end = nullptr;
        const double v = std::strtod(s.c_str(), &end);
        if (end == s.c_str()) return -1.0;
        std::string_view unit(end);
        while (!unit.empty() && unit.front() == ' ') unit.remove_prefix(1);
        if (unit.starts_with("KiB") || unit.starts_with("kB") || unit.starts_with("KB")) return v * 1024.0;
        if (unit.starts_with("MiB") || unit.starts_with("MB")) return v * 1024.0 * 1024.0;
        if (unit.starts_with("GiB") || unit.starts_with("GB")) return v * 1024.0 * 1024.0 * 1024.0;
        if (unit.starts_with("TiB") || unit.starts_with("TB")) return v * 1024.0 * 1024.0 * 1024.0 * 1024.0;
        return v;
    };

    std::sort(containers_.begin(), containers_.end(), [this, &parse_number](const DockerContainerInfo& a, const DockerContainerInfo& b) {
        int cmp = 0;
        auto cmp_num = [&](const std::string& x, const std::string& y) {
            const double vx = parse_number(x), vy = parse_number(y);
            return vx < vy ? -1 : (vx > vy ? 1 : 0);
        };
        switch (sort_col_) {
            case 0: cmp = _stricmp(a.name.c_str(), b.name.c_str()); break;
            case 1: cmp = _stricmp(a.status.c_str(), b.status.c_str()); break;
            case 2: cmp = cmp_num(a.cpu_percent, b.cpu_percent); break;
            case 3: cmp = cmp_num(a.mem_usage, b.mem_usage); break;
            case 4: cmp = cmp_num(a.mem_percent, b.mem_percent); break;
            case 5: cmp = cmp_num(a.net_io, b.net_io); break;
            case 6: cmp = _stricmp(a.image.c_str(), b.image.c_str()); break;
            case 7: cmp = _stricmp(a.ports.c_str(), b.ports.c_str()); break;
            case 8: cmp = _stricmp(a.id.c_str(), b.id.c_str()); break;
            default: break;
        }
        if (cmp == 0) cmp = _stricmp(a.name.c_str(), b.name.c_str());
        return sort_asc_ ? (cmp < 0) : (cmp > 0);
    });

    list_->Freeze();
    list_->DeleteAllItems();
    for (std::size_t i = 0; i < containers_.size(); ++i) {
        const auto& c = containers_[i];
        const int img = c.state == "running" ? 0 : (c.state == "exited" || c.state == "created" || c.state == "dead") ? 1 : 2;
        const auto row = list_->InsertItem(static_cast<long>(i), wxString::FromUTF8(c.name), img);
        if (i % 2 == 1) list_->SetItemBackgroundColour(row, theme::SurfaceAltBg());
        list_->SetItem(row, 1, wxString::FromUTF8(c.status));
        list_->SetItem(row, 2, wxString::FromUTF8(c.cpu_percent));
        list_->SetItem(row, 3, wxString::FromUTF8(c.mem_usage));
        list_->SetItem(row, 4, wxString::FromUTF8(c.mem_percent));
        list_->SetItem(row, 5, wxString::FromUTF8(c.net_io));
        list_->SetItem(row, 6, wxString::FromUTF8(c.image));
        list_->SetItem(row, 7, wxString::FromUTF8(c.ports));
        list_->SetItem(row, 8, wxString::FromUTF8(c.id));
    }
    list_->Thaw();
}

const DockerContainerInfo* DockerMonitorPanel::SelectedContainer() const {
    const auto idx = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    return (idx >= 0 && static_cast<std::size_t>(idx) < containers_.size()) ? &containers_[idx] : nullptr;
}

void DockerMonitorPanel::ContextMenu(wxContextMenuEvent& event) {
    if (event.GetPosition() != wxDefaultPosition) {
        int flags = 0;
        const auto row = list_->HitTest(list_->ScreenToClient(event.GetPosition()), flags);
        const auto prev = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
        if (prev >= 0) list_->SetItemState(prev, 0, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        if (row >= 0) list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    }
    const auto* c = SelectedContainer();
    if (!c) return;

    const auto quoted_id = PosixShellQuote(c->id);
    const auto display_name = wxString::FromUTF8(c->name.empty() ? c->id : c->name);

    enum { IdLogs = 2001, IdExecSh, IdRestart, IdStart, IdStop, IdCopyName };
    wxMenu menu;
    menu.Append(IdLogs, wxS("在终端跟踪日志 (docker logs -f --tail 100)"));
    menu.Append(IdExecSh, wxS("进入容器交互 Shell (docker exec -it … sh)"));
    menu.AppendSeparator();
    menu.Append(IdRestart, wxS("重启容器…"));
    menu.Append(IdStart, wxS("启动容器…"));
    menu.Append(IdStop, wxS("停止容器…"));
    menu.AppendSeparator();
    menu.Append(IdCopyName, wxS("复制容器名称与 ID"));

    const bool running = (c->state == "running");
    menu.Enable(IdExecSh, running);
    menu.Enable(IdStart, !running);
    menu.Enable(IdStop, running);

    menu.Bind(wxEVT_MENU, [this, quoted_id](wxCommandEvent&) {
        terminal_sender_("docker logs -f --tail 100 " + quoted_id + "\r");
    }, IdLogs);
    menu.Bind(wxEVT_MENU, [this, quoted_id](wxCommandEvent&) {
        terminal_sender_("docker exec -it " + quoted_id + " sh\r");
    }, IdExecSh);
    auto confirm_action = [this, quoted_id, display_name](const wxString& verb, const char* subcmd) {
        if (wxMessageBox(wxS("确认向当前终端发送命令以") + verb + wxS("容器 “") + display_name + wxS("”？"),
                wxS("确认 Docker 操作"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) == wxYES) {
            terminal_sender_(std::string("docker ") + subcmd + " " + quoted_id + "\r");
            if (client_) client_->RequestRefresh(true);
        }
    };
    menu.Bind(wxEVT_MENU, [confirm_action](wxCommandEvent&) { confirm_action(wxS("重启"), "restart"); }, IdRestart);
    menu.Bind(wxEVT_MENU, [confirm_action](wxCommandEvent&) { confirm_action(wxS("启动"), "start"); }, IdStart);
    menu.Bind(wxEVT_MENU, [confirm_action](wxCommandEvent&) { confirm_action(wxS("停止"), "stop"); }, IdStop);
    menu.Bind(wxEVT_MENU, [name = c->name, id = c->id](wxCommandEvent&) {
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(name + " (" + id + ")")));
            wxTheClipboard->Close();
        }
    }, IdCopyName);

    list_->PopupMenu(&menu);
}

void DockerMonitorPanel::Poll(bool connected, bool tab_selected) {
    refresh_btn_->Enable(connected);
    if (!connected) {
        if (last_connected_) {
            last_connected_ = false;
            client_.reset();
            containers_.clear();
            list_->DeleteAllItems();
            last_seq_ = 0;
            last_state_ = DockerState::Unknown;
            status_->SetForegroundColour(theme::TextSecondary());
            status_->SetLabel(wxS("SSH 未连接"));
        }
        return;
    }
    last_connected_ = true;

    try {
        const bool active_on_screen = tab_selected && IsShownOnScreen();
        if (!client_ && active_on_screen) {
            client_ = monitor_getter_();
        }
        if (!client_) return;
        client_->SetIncludeDocker(active_on_screen);

        const auto snap = client_->Snapshot();
        if (snap.sample_seq == last_seq_ && snap.docker_state == last_state_) return;
        last_seq_ = snap.sample_seq;
        last_state_ = snap.docker_state;

        if (snap.docker_state == DockerState::Unknown) {
            status_->SetForegroundColour(theme::TextSecondary());
            status_->SetLabel(wxS("正在检测远程 Docker 容器与资源状态…"));
            return;
        }
        if (snap.docker_state == DockerState::NotInstalled) {
            containers_.clear();
            list_->DeleteAllItems();
            status_->SetForegroundColour(theme::TextSecondary());
            status_->SetLabel(wxS("远程服务器未安装 Docker CLI"));
            return;
        }
        if (snap.docker_state == DockerState::PermissionOrDaemonError) {
            containers_.clear();
            list_->DeleteAllItems();
            status_->SetForegroundColour(theme::AccentAmber());
            status_->SetLabel(wxS("Docker 守护进程未运行，或当前 SSH 账号无权访问 /var/run/docker.sock"));
            return;
        }

        containers_ = snap.containers;
        std::size_t running_cnt = 0;
        for (const auto& c : containers_) {
            if (c.state == "running") ++running_cnt;
        }
        const std::size_t stopped_cnt = containers_.size() - running_cnt;
        status_->SetForegroundColour(theme::TextPrimary());
        status_->SetLabel(wxString::Format(wxS("Docker 运行正常  ·  运行中: %zu  ·  已停止/其他: %zu  ·  共 %zu 个容器（点击表头可排序，右键容器可执行日志/进入终端等操作）"),
            running_cnt, stopped_cnt, containers_.size()));

        RebuildContainerList();
    } catch (const std::exception& e) {
        status_->SetForegroundColour(theme::AccentRed());
        status_->SetLabel(wxString::FromUTF8(e.what()));
    }
}

} // namespace maple
