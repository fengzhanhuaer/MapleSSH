#pragma once
#include <wx/wx.h>
#include <wx/aui/auibook.h>
#include <wx/bmpbndl.h>
#include <wx/imaglist.h>
#include <wx/splitter.h>

namespace maple:: theme {

// Light modern workbench chrome (inspired by FinalShell)
inline wxColour ChromeBg()      { return wxColour(243, 246, 250); }
inline wxColour SurfaceBg()     { return wxColour(255, 255, 255); }
inline wxColour SurfaceAltBg()  { return wxColour(248, 250, 253); }
inline wxColour HeaderBg()      { return wxColour(236, 241, 247); }
inline wxColour BorderColor()   { return wxColour(216, 224, 234); }
inline wxColour TextPrimary()   { return wxColour(30, 41, 59); }
inline wxColour TextSecondary() { return wxColour(100, 116, 139); }
inline wxColour AccentBlue()    { return wxColour(37, 99, 235); }
inline wxColour AccentBlueSoft(){ return wxColour(219, 234, 254); }
inline wxColour AccentGreen()   { return wxColour(16, 185, 129); }
inline wxColour AccentAmber()   { return wxColour(245, 158, 11); }
inline wxColour AccentRed()     { return wxColour(239, 68, 68); }

// Deep petrol-slate terminal & command bar (FinalShell terminal aesthetic)
inline wxColour TermBgTop()     { return wxColour(19, 33, 46); }
inline wxColour TermBgBottom()  { return wxColour(26, 45, 62); }
inline wxColour TermFg()        { return wxColour(228, 236, 244); }
inline wxColour TermSelection() { return wxColour(38, 83, 125); }
inline wxColour TermCursor()    { return wxColour(34, 197, 94); }
inline wxColour CmdBarBg()      { return wxColour(15, 26, 37); }
inline wxColour CmdInputBg()    { return wxColour(24, 40, 56); }
inline wxColour CmdBorder()     { return wxColour(42, 64, 85); }

enum class UiIcon {
    MapleLogo,
    Plus,
    Edit,
    Connect,
    Disconnect,
    Reconnect,
    Key,
    CloudUpload,
    CloudDownload,
    Settings,
    Sidebar,
    BottomPane,
    Upgrade,
    FolderYellow,
    ServerIdle,
    ServerOnline,
    SerialIdle,
    SerialOnline,
    FileGeneric,
    FileCode,
    FileLink,
    Refresh,
    UpDir,
    DotGreen,
    DotGray,
    DotAmber
};

wxBitmap RenderIcon(UiIcon icon, int px_size);
wxBitmapBundle IconBundle(UiIcon icon, int base_dip = 16);

class FlatSplitterWindow final : public wxSplitterWindow {
public:
    FlatSplitterWindow(wxWindow* parent, wxColour sash_bg, wxColour line_color);
protected:
    void DrawSash(wxDC& dc) override;
private:
    wxColour sash_bg_;
    wxColour line_color_;
};

class MapleTabArt final : public wxAuiDefaultTabArt {
public:
    explicit MapleTabArt(bool compact_subtabs = false);
    wxAuiTabArt* Clone() override;
    void DrawBackground(wxDC& dc, wxWindow* wnd, const wxRect& rect) override;
    void DrawTab(wxDC& dc, wxWindow* wnd, const wxAuiNotebookPage& pane, const wxRect& in_rect,
        int close_button_state, wxRect* out_tab_rect, wxRect* out_button_rect, int* x_extent) override;
    wxSize GetTabSize(wxDC& dc, wxWindow* wnd, const wxString& caption, const wxBitmapBundle& bitmap,
        bool active, int close_button_state, int* x_extent) override;
private:
    bool compact_ = false;
};

} // namespace maple::theme
