#include "ui_theme.hpp"
#include <wx/dcmemory.h>
#include <wx/graphics.h>
#include <algorithm>
#include <cmath>

namespace maple::theme {

wxBitmap RenderIcon(UiIcon icon, int px_size) {
    px_size = std::max(12, px_size);
    wxImage img(px_size, px_size);
    img.InitAlpha();
    std::fill_n(img.GetAlpha(), static_cast<std::size_t>(px_size * px_size), static_cast<unsigned char>(0));
    wxBitmap bmp(img, 32);

    wxMemoryDC mdc(bmp);
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(mdc));
    if (!gc) return bmp;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);

    const double s = static_cast<double>(px_size);
    const double u = s / 16.0;
    auto stroke = [&](const wxColour& c, double w = 1.6) {
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c).Width(std::max(1.0, w * u)).Cap(wxCAP_ROUND).Join(wxJOIN_ROUND)));
    };

    switch (icon) {
        case UiIcon::MapleLogo: {
            const double m = s / 256.0;
            const double pad = 12.0 * m;
            const double w = s - 2.0 * pad;
            const double rad = 54.0 * m;
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(112, 151, 186, 150)).Width(std::max(0.7, 1.8 * m))));
            gc->SetBrush(gc->CreateLinearGradientBrush(pad, pad, s - pad, s - pad,
                wxColour(36, 56, 78), wxColour(12, 24, 39)));
            gc->DrawRoundedRectangle(pad, pad, w, w, rad);

            gc->PushState();
            gc->Translate(128.0 * m, 130.0 * m);
            // Leaf tip at the upper left, stem at the lower right.
            gc->Rotate(-45.0 * 3.14159265358979323846 / 180.0);
            gc->Scale(0.95, 0.95);
            gc->Translate(-128.0 * m, -128.0 * m);

            constexpr double pts[][2] = {
                {128, 26}, {144, 70}, {161, 59}, {153, 103}, {187, 79}, {191, 100},
                {218, 102}, {197, 130}, {208, 144}, {167, 160}, {175, 177}, {136, 171},
                {136, 211}, {133, 222}, {122, 222}, {120, 217}, {122, 171},
                {81, 177}, {89, 160}, {48, 144}, {59, 130}, {38, 102},
                {65, 100}, {69, 79}, {103, 103}, {95, 59}, {112, 70}
            };
            auto leaf = gc->CreatePath();
            leaf.MoveToPoint(pts[0][0] * m, pts[0][1] * m);
            for (std::size_t i = 1; i < std::size(pts); ++i) {
                leaf.AddLineToPoint(pts[i][0] * m, pts[i][1] * m);
            }
            leaf.CloseSubpath();
            gc->SetPen(*wxTRANSPARENT_PEN);

            gc->PushState();
            gc->Translate(0.0, 4.0 * m);
            gc->SetBrush(wxBrush(wxColour(2, 8, 18, 72)));
            gc->FillPath(leaf);
            gc->PopState();

            wxGraphicsGradientStops warmth(wxColour(255, 184, 83), wxColour(218, 56, 66));
            warmth.Add(wxColour(255, 119, 51), 0.48f);
            gc->SetBrush(gc->CreateLinearGradientBrush(84.0 * m, 28.0 * m, 158.0 * m, 216.0 * m, warmth));
            gc->FillPath(leaf);

            if (px_size >= 32) {
                // A translucent facet gives the leaf depth without cluttering its silhouette.
                auto facet = gc->CreatePath();
                facet.MoveToPoint(128.0 * m, 26.0 * m);
                facet.AddLineToPoint(128.0 * m, 170.0 * m);
                facet.AddLineToPoint(81.0 * m, 177.0 * m);
                facet.AddLineToPoint(116.0 * m, 148.0 * m);
                facet.CloseSubpath();
                gc->SetBrush(wxBrush(wxColour(255, 230, 181, 28)));
                gc->FillPath(facet);
                gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 238, 205, 120))
                    .Width(std::max(0.65, 2.2 * m)).Cap(wxCAP_ROUND)));
                gc->StrokeLine(128.0 * m, 191.0 * m, 128.0 * m, 68.0 * m);
                gc->StrokeLine(128.0 * m, 151.0 * m, 181.0 * m, 113.0 * m);
                gc->StrokeLine(128.0 * m, 151.0 * m, 75.0 * m, 113.0 * m);
            }
            gc->PopState();
            break;
        }
        case UiIcon::Plus: {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(AccentBlueSoft())));
            gc->DrawRoundedRectangle(1.5 * u, 1.5 * u, 13.0 * u, 13.0 * u, 3.2 * u);
            stroke(AccentBlue(), 1.8);
            gc->StrokeLine(8.0 * u, 4.5 * u, 8.0 * u, 11.5 * u);
            gc->StrokeLine(4.5 * u, 8.0 * u, 11.5 * u, 8.0 * u);
            break;
        }
        case UiIcon::Edit: {
            stroke(wxColour(71, 85, 105), 1.6);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            auto path = gc->CreatePath();
            path.MoveToPoint(10.8 * u, 2.6 * u);
            path.AddLineToPoint(13.4 * u, 5.2 * u);
            path.AddLineToPoint(6.0 * u, 12.6 * u);
            path.AddLineToPoint(2.8 * u, 13.2 * u);
            path.AddLineToPoint(3.4 * u, 10.0 * u);
            path.CloseSubpath();
            gc->StrokePath(path);
            break;
        }
        case UiIcon::Connect: {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(AccentGreen())));
            auto bolt = gc->CreatePath();
            bolt.MoveToPoint(9.2 * u, 1.6 * u);
            bolt.AddLineToPoint(3.6 * u, 8.8 * u);
            bolt.AddLineToPoint(7.6 * u, 8.8 * u);
            bolt.AddLineToPoint(6.6 * u, 14.4 * u);
            bolt.AddLineToPoint(12.4 * u, 7.0 * u);
            bolt.AddLineToPoint(8.4 * u, 7.0 * u);
            bolt.CloseSubpath();
            gc->FillPath(bolt);
            break;
        }
        case UiIcon::Disconnect: {
            stroke(AccentRed(), 1.8);
            gc->StrokeLine(4.2 * u, 4.2 * u, 11.8 * u, 11.8 * u);
            gc->StrokeLine(11.8 * u, 4.2 * u, 4.2 * u, 11.8 * u);
            break;
        }
        case UiIcon::Reconnect:
        case UiIcon::Refresh: {
            stroke(AccentBlue(), 1.7);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            auto arc = gc->CreatePath();
            arc.AddArc(8.0 * u, 8.0 * u, 5.0 * u, -0.6, 4.5, true);
            gc->StrokePath(arc);
            auto head = gc->CreatePath();
            head.MoveToPoint(10.6 * u, 2.2 * u);
            head.AddLineToPoint(13.2 * u, 4.8 * u);
            head.AddLineToPoint(9.8 * u, 5.4 * u);
            gc->StrokePath(head);
            break;
        }
        case UiIcon::UpDir: {
            stroke(wxColour(71, 85, 105), 1.8);
            gc->StrokeLine(8.0 * u, 13.0 * u, 8.0 * u, 3.5 * u);
            gc->StrokeLine(4.5 * u, 7.0 * u, 8.0 * u, 3.5 * u);
            gc->StrokeLine(11.5 * u, 7.0 * u, 8.0 * u, 3.5 * u);
            break;
        }
        case UiIcon::Key: {
            stroke(AccentAmber(), 1.7);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawEllipse(2.2 * u, 4.8 * u, 5.6 * u, 5.6 * u);
            gc->StrokeLine(7.8 * u, 7.6 * u, 13.8 * u, 7.6 * u);
            gc->StrokeLine(11.2 * u, 7.6 * u, 11.2 * u, 10.4 * u);
            gc->StrokeLine(13.4 * u, 7.6 * u, 13.4 * u, 10.0 * u);
            break;
        }
        case UiIcon::CloudUpload: {
            stroke(AccentBlue(), 1.6);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawRoundedRectangle(2.2 * u, 9.5 * u, 11.6 * u, 3.8 * u, 1.8 * u);
            gc->StrokeLine(8.0 * u, 10.6 * u, 8.0 * u, 3.0 * u);
            gc->StrokeLine(5.0 * u, 6.0 * u, 8.0 * u, 3.0 * u);
            gc->StrokeLine(11.0 * u, 6.0 * u, 8.0 * u, 3.0 * u);
            break;
        }
        case UiIcon::CloudDownload: {
            stroke(wxColour(14, 165, 233), 1.6);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawRoundedRectangle(2.2 * u, 10.2 * u, 11.6 * u, 3.2 * u, 1.5 * u);
            gc->StrokeLine(8.0 * u, 2.6 * u, 8.0 * u, 9.6 * u);
            gc->StrokeLine(5.0 * u, 6.8 * u, 8.0 * u, 9.8 * u);
            gc->StrokeLine(11.0 * u, 6.8 * u, 8.0 * u, 9.8 * u);
            break;
        }
        case UiIcon::Settings: {
            stroke(wxColour(71, 85, 105), 1.6);
            gc->StrokeLine(2.5 * u, 4.5 * u, 13.5 * u, 4.5 * u);
            gc->StrokeLine(2.5 * u, 8.0 * u, 13.5 * u, 8.0 * u);
            gc->StrokeLine(2.5 * u, 11.5 * u, 13.5 * u, 11.5 * u);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(AccentBlue())));
            gc->DrawEllipse(5.0 * u, 3.0 * u, 3.0 * u, 3.0 * u);
            gc->DrawEllipse(9.2 * u, 6.5 * u, 3.0 * u, 3.0 * u);
            gc->DrawEllipse(4.2 * u, 10.0 * u, 3.0 * u, 3.0 * u);
            break;
        }
        case UiIcon::Sidebar: {
            stroke(wxColour(71, 85, 105), 1.5);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawRoundedRectangle(2.0 * u, 2.5 * u, 12.0 * u, 11.0 * u, 2.0 * u);
            gc->StrokeLine(6.2 * u, 2.5 * u, 6.2 * u, 13.5 * u);
            break;
        }
        case UiIcon::BottomPane: {
            stroke(wxColour(71, 85, 105), 1.5);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawRoundedRectangle(2.0 * u, 2.5 * u, 12.0 * u, 11.0 * u, 2.0 * u);
            gc->StrokeLine(2.0 * u, 9.2 * u, 14.0 * u, 9.2 * u);
            break;
        }
        case UiIcon::Upgrade: {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(AccentBlue())));
            gc->DrawEllipse(1.6 * u, 1.6 * u, 12.8 * u, 12.8 * u);
            stroke(*wxWHITE, 1.8);
            gc->StrokeLine(8.0 * u, 11.4 * u, 8.0 * u, 4.6 * u);
            gc->StrokeLine(5.2 * u, 7.4 * u, 8.0 * u, 4.6 * u);
            gc->StrokeLine(10.8 * u, 7.4 * u, 8.0 * u, 4.6 * u);
            break;
        }
        case UiIcon::FolderYellow: {
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(217, 154, 38)).Width(1.0 * u)));
            gc->SetBrush(gc->CreateBrush(wxBrush(wxColour(251, 191, 36))));
            auto tab = gc->CreatePath();
            tab.MoveToPoint(1.5 * u, 4.5 * u);
            tab.AddLineToPoint(1.5 * u, 3.0 * u);
            tab.AddLineToPoint(6.2 * u, 3.0 * u);
            tab.AddLineToPoint(7.6 * u, 4.5 * u);
            tab.AddLineToPoint(14.5 * u, 4.5 * u);
            tab.AddLineToPoint(14.5 * u, 13.0 * u);
            tab.AddLineToPoint(1.5 * u, 13.0 * u);
            tab.CloseSubpath();
            gc->DrawPath(tab);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(wxColour(253, 212, 88))));
            gc->DrawRoundedRectangle(1.8 * u, 5.6 * u, 12.4 * u, 7.1 * u, 1.2 * u);
            break;
        }
        case UiIcon::ServerIdle:
        case UiIcon::ServerOnline: {
            const bool online = icon == UiIcon::ServerOnline;
            stroke(online ? wxColour(37, 99, 235) : wxColour(100, 116, 139), 1.4);
            gc->SetBrush(gc->CreateBrush(wxBrush(online ? wxColour(239, 246, 255) : wxColour(248, 250, 252))));
            gc->DrawRoundedRectangle(2.0 * u, 2.5 * u, 11.5 * u, 4.5 * u, 1.2 * u);
            gc->DrawRoundedRectangle(2.0 * u, 8.5 * u, 11.5 * u, 4.5 * u, 1.2 * u);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(online ? AccentGreen() : wxColour(148, 163, 184))));
            gc->DrawEllipse(10.5 * u, 10.0 * u, 3.6 * u, 3.6 * u);
            break;
        }
        case UiIcon::SerialIdle:
        case UiIcon::SerialOnline: {
            const bool online = icon == UiIcon::SerialOnline;
            const wxColour frame = online ? wxColour(37, 99, 235) : wxColour(100, 116, 139);
            stroke(frame, 1.4);
            gc->SetBrush(gc->CreateBrush(wxBrush(online ? wxColour(239, 246, 255) : wxColour(248, 250, 252))));
            gc->DrawRoundedRectangle(2.0 * u, 4.0 * u, 12.0 * u, 8.0 * u, 2.0 * u);
            // Serial DB9-style pins
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(frame)));
            for (int p = 0; p < 4; ++p) gc->DrawEllipse((4.0 + p * 2.4) * u, 6.0 * u, 1.4 * u, 1.4 * u);
            for (int p = 0; p < 3; ++p) gc->DrawEllipse((5.2 + p * 2.4) * u, 8.8 * u, 1.4 * u, 1.4 * u);
            if (online) {
                gc->SetBrush(gc->CreateBrush(wxBrush(AccentGreen())));
                gc->DrawEllipse(11.0 * u, 10.5 * u, 3.8 * u, 3.8 * u);
            }
            break;
        }
        case UiIcon::FileGeneric:
        case UiIcon::FileCode:
        case UiIcon::FileLink: {
            const wxColour border = icon == UiIcon::FileCode ? AccentBlue() :
                                    icon == UiIcon::FileLink ? wxColour(14, 165, 233) : wxColour(148, 163, 184);
            stroke(border, 1.3);
            gc->SetBrush(gc->CreateBrush(wxBrush(*wxWHITE)));
            gc->DrawRoundedRectangle(3.0 * u, 1.8 * u, 10.0 * u, 12.4 * u, 1.4 * u);
            stroke(border, 1.2);
            gc->StrokeLine(5.2 * u, 6.2 * u, 10.8 * u, 6.2 * u);
            gc->StrokeLine(5.2 * u, 9.0 * u, 10.8 * u, 9.0 * u);
            if (icon == UiIcon::FileLink) {
                stroke(AccentGreen(), 1.5);
                gc->StrokeLine(6.0 * u, 11.8 * u, 10.5 * u, 11.8 * u);
            }
            break;
        }
        case UiIcon::DotGreen:
        case UiIcon::DotGray:
        case UiIcon::DotAmber: {
            const wxColour c = icon == UiIcon::DotGreen ? AccentGreen() :
                               icon == UiIcon::DotAmber ? AccentAmber() : wxColour(148, 163, 184);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(gc->CreateBrush(wxBrush(c)));
            gc->DrawEllipse(4.2 * u, 4.2 * u, 7.6 * u, 7.6 * u);
            break;
        }
    }
    mdc.SelectObject(wxNullBitmap);
    return bmp;
}

wxBitmapBundle IconBundle(UiIcon icon, int base_dip) {
    wxVector<wxBitmap> bitmaps;
    bitmaps.push_back(RenderIcon(icon, base_dip));
    bitmaps.push_back(RenderIcon(icon, base_dip * 3 / 2));
    bitmaps.push_back(RenderIcon(icon, base_dip * 2));
    return wxBitmapBundle::FromBitmaps(bitmaps);
}

FlatSplitterWindow::FlatSplitterWindow(wxWindow* parent, wxColour sash_bg, wxColour line_color)
    : wxSplitterWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxBORDER_NONE),
      sash_bg_(sash_bg), line_color_(line_color) {
    SetBackgroundColour(sash_bg_);
}

void FlatSplitterWindow::DrawSash(wxDC& dc) {
    if (!IsSplit()) return;
    const auto sz = GetClientSize();
    const auto pos = GetSashPosition();
    const auto sash = GetSashSize();
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(sash_bg_));
    if (GetSplitMode() == wxSPLIT_VERTICAL) {
        dc.DrawRectangle(pos, 0, sash, sz.y);
        dc.SetPen(wxPen(line_color_, 1));
        dc.DrawLine(pos + sash / 2, 0, pos + sash / 2, sz.y);
    } else {
        dc.DrawRectangle(0, pos, sz.x, sash);
        dc.SetPen(wxPen(line_color_, 1));
        dc.DrawLine(0, pos + sash / 2, sz.x, pos + sash / 2);
    }
}

MapleTabArt::MapleTabArt(bool compact_subtabs) : compact_(compact_subtabs) {
    const int pt = compact_ ? 9 : 10;
    m_normalFont = wxFont(wxFontInfo(pt).FaceName("Microsoft YaHei UI"));
    m_selectedFont = wxFont(wxFontInfo(pt).FaceName("Microsoft YaHei UI").Bold());
    m_measuringFont = m_selectedFont;
}

wxAuiTabArt* MapleTabArt::Clone() {
    return new MapleTabArt(*this);
}

void MapleTabArt::DrawBackground(wxDC& dc, wxWindow*, const wxRect& rect) {
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(HeaderBg()));
    dc.DrawRectangle(rect);
    dc.SetPen(wxPen(BorderColor(), 1));
    dc.DrawLine(rect.GetLeft(), rect.GetBottom(), rect.GetRight() + 1, rect.GetBottom());
}

wxSize MapleTabArt::GetTabSize(wxDC& dc, wxWindow* wnd, const wxString& caption,
    const wxBitmapBundle& bitmap, bool active, int close_button_state, int* x_extent) {
    auto sz = wxAuiDefaultTabArt::GetTabSize(dc, wnd, caption, bitmap, active, close_button_state, x_extent);
    const int target_h = wnd->FromDIP(compact_ ? 30 : 34);
    sz.y = std::max(sz.y, target_h);
    sz.x += wnd->FromDIP(compact_ ? 14 : 18);
    if (x_extent) *x_extent = sz.x;
    return sz;
}

void MapleTabArt::DrawTab(wxDC& dc, wxWindow* wnd, const wxAuiNotebookPage& page, const wxRect& in_rect,
    int close_button_state, wxRect* out_tab_rect, wxRect* out_button_rect, int* x_extent) {
    wxSize tab_size = GetTabSize(dc, wnd, page.caption, page.bitmap, page.active, close_button_state, x_extent);
    wxRect tab_rect(in_rect.x, in_rect.y + wnd->FromDIP(compact_ ? 2 : 3), tab_size.x, in_rect.height - wnd->FromDIP(compact_ ? 2 : 3));
    if (tab_rect.GetRight() > in_rect.GetRight()) {
        tab_rect.width = std::max(0, in_rect.GetRight() - tab_rect.x);
    }
    *out_tab_rect = tab_rect;
    *out_button_rect = wxRect();
    if (tab_rect.width <= 4) return;

    wxDCClipper clip(dc, tab_rect);
    if (page.active) {
        dc.SetPen(wxPen(BorderColor(), 1));
        dc.SetBrush(wxBrush(SurfaceBg()));
        dc.DrawRectangle(tab_rect.x, tab_rect.y, tab_rect.width, tab_rect.height + 2);
        // Active top highlight bar (FinalShell / modern IDE style)
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(compact_ ? AccentBlue() : AccentGreen()));
        dc.DrawRectangle(tab_rect.x + 1, tab_rect.y, std::max(1, tab_rect.width - 2), wnd->FromDIP(3));
    } else {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(HeaderBg()));
        dc.DrawRectangle(tab_rect);
        dc.SetPen(wxPen(BorderColor(), 1));
        dc.DrawLine(tab_rect.GetRight(), tab_rect.y + wnd->FromDIP(6), tab_rect.GetRight(), tab_rect.GetBottom() - wnd->FromDIP(6));
        dc.DrawLine(tab_rect.GetLeft(), tab_rect.GetBottom(), tab_rect.GetRight() + 1, tab_rect.GetBottom());
    }

    int cur_x = tab_rect.x + wnd->FromDIP(compact_ ? 10 : 12);
    if (page.bitmap.IsOk()) {
        const auto bmp = page.bitmap.GetBitmapFor(wnd);
        dc.DrawBitmap(bmp, cur_x, tab_rect.y + (tab_rect.height - bmp.GetHeight()) / 2, true);
        cur_x += bmp.GetWidth() + wnd->FromDIP(6);
    }

    int close_reserved = 0;
    if (close_button_state != wxAUI_BUTTON_STATE_HIDDEN) {
        const int btn_sz = wnd->FromDIP(16);
        close_reserved = btn_sz + wnd->FromDIP(8);
        wxRect btn_rect(tab_rect.GetRight() - btn_sz - wnd->FromDIP(6), tab_rect.y + (tab_rect.height - btn_sz) / 2, btn_sz, btn_sz);
        *out_button_rect = btn_rect;
        if (close_button_state == wxAUI_BUTTON_STATE_HOVER || close_button_state == wxAUI_BUTTON_STATE_PRESSED) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(wxColour(254, 226, 226)));
            dc.DrawRoundedRectangle(btn_rect, wnd->FromDIP(3));
        }
        const wxColour x_col = (close_button_state == wxAUI_BUTTON_STATE_HOVER || close_button_state == wxAUI_BUTTON_STATE_PRESSED)
                                   ? AccentRed() : TextSecondary();
        dc.SetPen(wxPen(x_col, std::max(1, wnd->FromDIP(1))));
        const int pad = wnd->FromDIP(4);
        dc.DrawLine(btn_rect.x + pad, btn_rect.y + pad, btn_rect.GetRight() - pad, btn_rect.GetBottom() - pad);
        dc.DrawLine(btn_rect.GetRight() - pad, btn_rect.y + pad, btn_rect.x + pad, btn_rect.GetBottom() - pad);
    }

    dc.SetFont(page.active ? m_selectedFont : m_normalFont);
    dc.SetTextForeground(page.active ? TextPrimary() : TextSecondary());
    const int avail_w = std::max(0, tab_rect.GetRight() - close_reserved - cur_x - wnd->FromDIP(4));
    const wxString shown = wxControl::Ellipsize(page.caption, dc, wxELLIPSIZE_END, avail_w);
    const auto text_ext = dc.GetTextExtent(shown);
    dc.DrawText(shown, cur_x, tab_rect.y + (tab_rect.height - text_ext.y) / 2 + wnd->FromDIP(1));
}

} // namespace maple::theme
