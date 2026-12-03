#include "terminal.hpp"
#include "terminal_cells.hpp"
#include "ui_theme.hpp"
#include <wx/dcbuffer.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/graphics.h>
#include <algorithm>
#include <array>
#include <tuple>

namespace maple {
namespace {
constexpr std::uint8_t DefaultBgR = 19;
constexpr std::uint8_t DefaultBgG = 33;
constexpr std::uint8_t DefaultBgB = 46;

wxString CellText(const VTermScreenCell& cell) {
    wxString output;
    for (const auto character : cell.chars) { if (!character) break; output += wxUniChar(character); }
    if (output.empty()) output = " ";
    return output;
}
VTermModifier Modifiers(const wxKeyEvent& event) {
    int modifiers = VTERM_MOD_NONE;
    if (event.ShiftDown()) modifiers |= VTERM_MOD_SHIFT;
    if (event.AltDown()) modifiers |= VTERM_MOD_ALT;
    if (event.ControlDown()) modifiers |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(modifiers);
}
void ConfigurePalette(VTermState* state) {
    // High-contrast ANSI 16 palette tuned for FinalShell deep petrol-slate background
    constexpr std::array<std::array<std::uint8_t, 3>, 16> ansi{{
        {24, 38, 52},     // 0 Black
        {248, 113, 113},  // 1 Red
        {52, 211, 153},   // 2 Green
        {251, 191, 36},   // 3 Yellow
        {96, 165, 250},   // 4 Blue (readable on dark slate!)
        {192, 132, 252},  // 5 Magenta
        {34, 211, 238},   // 6 Cyan
        {226, 232, 240},  // 7 White
        {100, 116, 139},  // 8 Bright Black
        {252, 165, 165},  // 9 Bright Red
        {74, 222, 128},   // 10 Bright Green
        {253, 224, 71},   // 11 Bright Yellow
        {147, 197, 253},  // 12 Bright Blue
        {216, 180, 254},  // 13 Bright Magenta
        {103, 232, 249},  // 14 Bright Cyan
        {248, 250, 252},  // 15 Bright White
    }};
    for (int idx = 0; idx < 16; ++idx) {
        VTermColor col{};
        vterm_color_rgb(&col, ansi[idx][0], ansi[idx][1], ansi[idx][2]);
        vterm_state_set_palette_color(state, idx, &col);
    }
}
}

TerminalPanel::TerminalPanel(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxBORDER_NONE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(theme::TermBgTop());
    pad_x_ = FromDIP(8);
    pad_y_ = FromDIP(6);
    terminal_ = vterm_new(rows_, columns_);
    if (!terminal_) throw std::runtime_error("无法分配终端");
    vterm_set_utf8(terminal_, 1);
    screen_ = vterm_obtain_screen(terminal_);
    static const VTermScreenCallbacks callbacks{nullptr, nullptr, nullptr, Property, nullptr, nullptr, PushLine, PopLine, nullptr};
    vterm_screen_set_callbacks(screen_, &callbacks, this);
    vterm_output_set_callback(terminal_, Output, this);
    vterm_screen_enable_altscreen(screen_, 1);
    VTermColor foreground;
    VTermColor background;
    vterm_color_rgb(&foreground, 228, 236, 244);
    vterm_color_rgb(&background, DefaultBgR, DefaultBgG, DefaultBgB);
    vterm_screen_set_default_colors(screen_, &foreground, &background);
    ConfigurePalette(vterm_obtain_state(terminal_));
    vterm_screen_reset(screen_, 1);
    ConfigurePalette(vterm_obtain_state(terminal_));

    Bind(wxEVT_PAINT, &TerminalPanel::Paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& event) { Recalculate(); event.Skip(); });
    Bind(wxEVT_KEY_DOWN, &TerminalPanel::Key, this);
    Bind(wxEVT_CHAR, &TerminalPanel::Character, this);
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event) {
        SetFocus();
        const auto click = event.GetPosition();
        if (has_selection_ && !dragging_) {
            if (copy_pill_rect_.Contains(click)) {
                Copy();
                has_selection_ = false;
                Refresh(false);
                return;
            }
            if (paste_pill_rect_.Contains(click)) {
                has_selection_ = false;
                Paste();
                return;
            }
        }
        anchor_ = selection_end_ = Position(click);
        dragging_ = true;
        has_selection_ = false;
        copy_pill_rect_ = wxRect();
        paste_pill_rect_ = wxRect();
        CaptureMouse();
        Refresh(false);
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& event) {
        if (dragging_) {
            selection_end_ = Position(event.GetPosition());
            has_selection_ = selection_end_ != anchor_;
            Refresh(false);
        }
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
        dragging_ = false;
        if (HasCapture()) ReleaseMouse();
        if (has_selection_) Refresh(false);
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { dragging_ = false; });
    Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { if (has_selection_) { Copy(); has_selection_ = false; Refresh(false); } else Paste(); });
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& event) {
        if (event.ControlDown()) { font_size_ = std::clamp(font_size_ + (event.GetWheelRotation() > 0 ? 1 : -1), 7, 30); Recalculate(); }
        else if (!alternate_) { scroll_offset_ = std::clamp(scroll_offset_ + (event.GetWheelRotation() > 0 ? 3 : -3), 0, static_cast<int>(history_.size())); Refresh(false); }
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& event) { vterm_state_focus_in(vterm_obtain_state(terminal_)); Refresh(false); event.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& event) { vterm_state_focus_out(vterm_obtain_state(terminal_)); Refresh(false); event.Skip(); });
    Recalculate();
}

TerminalPanel::~TerminalPanel() { if (HasCapture()) ReleaseMouse(); if (terminal_) vterm_free(terminal_); }

void TerminalPanel::Output(const char* bytes, std::size_t size, void* user) {
    auto* panel = static_cast<TerminalPanel*>(user);
    if (panel->sender_) panel->sender_(std::string(bytes, size));
}

int TerminalPanel::Property(VTermProp property, VTermValue* value, void* user) {
    auto* panel = static_cast<TerminalPanel*>(user);
    if (property == VTERM_PROP_ALTSCREEN) { panel->alternate_ = value->boolean != 0; panel->scroll_offset_ = 0; panel->has_selection_ = false; }
    if (property == VTERM_PROP_CURSORVISIBLE) panel->cursor_visible_ = value->boolean != 0;
    return 1;
}

int TerminalPanel::PushLine(int columns, const VTermScreenCell* cells, void* user) {
    auto* panel = static_cast<TerminalPanel*>(user);
    panel->history_.emplace_back(cells, cells + columns);
    panel->history_cells_ += columns;
    if (panel->scroll_offset_) ++panel->scroll_offset_;
    while (panel->history_.size() > 2000 || panel->history_cells_ > 100000) {
        panel->history_cells_ -= panel->history_.front().size();
        panel->history_.pop_front();
        if (panel->anchor_.y > 0) --panel->anchor_.y;
        if (panel->selection_end_.y > 0) --panel->selection_end_.y;
    }
    panel->scroll_offset_ = std::min(panel->scroll_offset_, static_cast<int>(panel->history_.size()));
    return 1;
}

int TerminalPanel::PopLine(int columns, VTermScreenCell* cells, void* user) {
    auto* panel = static_cast<TerminalPanel*>(user);
    if (panel->history_.empty()) return 0;
    const auto& line = panel->history_.back();
    std::fill(cells, cells + columns, VTermScreenCell{});
    std::copy_n(line.begin(), std::min<std::size_t>(line.size(), columns), cells);
    panel->history_cells_ -= line.size();
    panel->history_.pop_back();
    panel->scroll_offset_ = std::min(panel->scroll_offset_, static_cast<int>(panel->history_.size()));
    return 1;
}

void TerminalPanel::Feed(std::string_view text) {
    vterm_input_write(terminal_, text.data(), text.size());
    vterm_screen_flush_damage(screen_);
    Refresh(false);
}

void TerminalPanel::FeedStatus(std::string_view text) {
    VTermPos cursor{};
    vterm_state_get_cursorpos(vterm_obtain_state(terminal_), &cursor);
    Feed(FormatTerminalStatus(text, cursor.col == 0));
}

void TerminalPanel::ScrollToBottom() {
    if (scroll_offset_ != 0) {
        scroll_offset_ = 0;
        Refresh(false);
    }
}

void TerminalPanel::Clear() {
    history_.clear();
    history_cells_ = 0;
    scroll_offset_ = 0;
    has_selection_ = false;
    vterm_screen_reset(screen_, 1);
    ConfigurePalette(vterm_obtain_state(terminal_));
    Refresh(false);
}

void TerminalPanel::Recalculate() {
    pad_x_ = FromDIP(8);
    pad_y_ = FromDIP(6);
    SetFont(wxFont(wxFontInfo(font_size_).FaceName("Cascadia Mono").Family(wxFONTFAMILY_TELETYPE)));
    wxClientDC measure(this);
    measure.SetFont(GetFont());
    const auto extent = measure.GetTextExtent("M");
    cell_width_ = std::max(1, extent.x);
    cell_height_ = std::max(1, extent.y + FromDIP(2));
    const auto size = GetClientSize();
    const int usable_w = std::max(cell_width_ * 2, size.x - pad_x_ * 2 - FromDIP(6));
    const int usable_h = std::max(cell_height_ * 2, size.y - pad_y_ * 2);
    const auto new_rows = std::clamp(usable_h / cell_height_, 2, 300);
    const auto new_columns = std::clamp(usable_w / cell_width_, 2, 500);
    if (rows_ != new_rows || columns_ != new_columns) {
        rows_ = new_rows; columns_ = new_columns;
        vterm_set_size(terminal_, rows_, columns_);
        if (resize_) resize_(rows_, columns_);
        has_selection_ = false;
    }
    Refresh(false);
}

VTermScreenCell TerminalPanel::Cell(int absolute_row, int column) const {
    VTermScreenCell cell{};
    if (absolute_row >= 0 && absolute_row < static_cast<int>(history_.size())) {
        const auto& line = history_[absolute_row];
        if (column >= 0 && column < static_cast<int>(line.size())) cell = line[column];
    } else {
        const auto row = absolute_row - static_cast<int>(history_.size());
        if (row >= 0 && row < rows_ && column >= 0 && column < columns_) vterm_screen_get_cell(screen_, {row, column}, &cell);
    }
    return cell;
}

wxPoint TerminalPanel::Position(const wxPoint& point) const {
    const int gx = std::max(0, point.x - pad_x_);
    const int gy = std::max(0, point.y - pad_y_);
    return {std::clamp(gx / cell_width_, 0, columns_ - 1),
        static_cast<int>(history_.size()) - scroll_offset_ + std::clamp(gy / cell_height_, 0, rows_ - 1)};
}

bool TerminalPanel::Selected(int row, int column) const {
    if (!has_selection_) return false;
    auto first = std::pair(anchor_.y, anchor_.x);
    auto last = std::pair(selection_end_.y, selection_end_.x);
    if (last < first) std::swap(first, last);
    return std::pair(row, column) >= first && std::pair(row, column) <= last;
}

void TerminalPanel::Paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC canvas(this);
    const auto client = GetClientSize();
    // Subtle vertical petrol-slate gradient backdrop like FinalShell
    canvas.GradientFillLinear(wxRect(0, 0, client.x, client.y), theme::TermBgTop(), theme::TermBgBottom(), wxSOUTH);

    const auto normal_font = GetFont();
    const int text_vpad = std::max(0, (cell_height_ - normal_font.GetPixelSize().y) / 2);

    for (int row = 0; row < rows_; ++row) {
        const int absolute_row = static_cast<int>(history_.size()) - scroll_offset_ + row;
        const int py = pad_y_ + row * cell_height_;
        for (int column = 0; column < columns_; ++column) {
            auto cell = Cell(absolute_row, column);
            if (IsContinuation(cell)) continue;
            vterm_screen_convert_color_to_rgb(screen_, &cell.fg);
            vterm_screen_convert_color_to_rgb(screen_, &cell.bg);
            wxColour foreground(cell.fg.rgb.red, cell.fg.rgb.green, cell.fg.rgb.blue);
            wxColour background(cell.bg.rgb.red, cell.bg.rgb.green, cell.bg.rgb.blue);
            bool custom_bg = (cell.bg.rgb.red != DefaultBgR || cell.bg.rgb.green != DefaultBgG || cell.bg.rgb.blue != DefaultBgB);
            if (cell.attrs.reverse) {
                std::swap(foreground, background);
                custom_bg = true;
            }
            if (Selected(absolute_row, column)) {
                foreground = *wxWHITE;
                background = theme::TermSelection();
                custom_bg = true;
            }
            const auto width = std::max(1, static_cast<int>(cell.width));
            const int px = pad_x_ + column * cell_width_;
            if (custom_bg) {
                canvas.SetPen(*wxTRANSPARENT_PEN);
                canvas.SetBrush(wxBrush(background));
                canvas.DrawRectangle(px, py, width * cell_width_, cell_height_);
            }
            const auto text = CellText(cell);
            if (!cell.attrs.conceal && (text != " " || cell.attrs.underline)) {
                auto font = normal_font;
                if (cell.attrs.bold) font.MakeBold();
                if (cell.attrs.italic) font.MakeItalic();
                if (cell.attrs.underline) font.MakeUnderlined();
                canvas.SetFont(font);
                canvas.SetTextForeground(foreground);
                canvas.DrawText(text, px, py + std::min(FromDIP(1), text_vpad));
            }
        }
    }

    // Vibrant FinalShell green cursor
    if (!scroll_offset_ && cursor_visible_) {
        VTermPos cursor{};
        vterm_state_get_cursorpos(vterm_obtain_state(terminal_), &cursor);
        const int cx = pad_x_ + cursor.col * cell_width_;
        const int cy = pad_y_ + cursor.row * cell_height_;
        if (HasFocus()) {
            canvas.SetPen(*wxTRANSPARENT_PEN);
            canvas.SetBrush(wxBrush(theme::TermCursor()));
            canvas.DrawRectangle(cx, cy + 1, std::max(2, cell_width_), cell_height_ - 2);
            // Draw character under block cursor in dark contrast for crisp legibility
            const int abs_row = static_cast<int>(history_.size()) + cursor.row;
            const auto under = Cell(abs_row, cursor.col);
            const auto txt = CellText(under);
            if (txt != " ") {
                canvas.SetFont(normal_font);
                canvas.SetTextForeground(theme::TermBgTop());
                canvas.DrawText(txt, cx, cy + FromDIP(1));
            }
        } else {
            canvas.SetPen(wxPen(theme::TermCursor(), 1));
            canvas.SetBrush(*wxTRANSPARENT_BRUSH);
            canvas.DrawRectangle(cx, cy + 1, cell_width_, cell_height_ - 2);
        }
    }

    // Subtle history scroll thumb on the right edge
    if (!alternate_ && !history_.empty()) {
        const int track_w = FromDIP(5);
        const int track_x = client.x - track_w - FromDIP(2);
        const int track_h = std::max(FromDIP(24), client.y - FromDIP(8));
        const double total_lines = static_cast<double>(history_.size() + rows_);
        const int thumb_h = std::max(FromDIP(20), static_cast<int>(track_h * (rows_ / total_lines)));
        const double ratio = static_cast<double>(history_.size() - scroll_offset_) / static_cast<double>(history_.size());
        const int thumb_y = FromDIP(4) + static_cast<int>((track_h - thumb_h) * std::clamp(ratio, 0.0, 1.0));
        canvas.SetPen(*wxTRANSPARENT_PEN);
        canvas.SetBrush(wxBrush(scroll_offset_ > 0 ? wxColour(96, 165, 250) : wxColour(55, 78, 102)));
        canvas.DrawRoundedRectangle(track_x, thumb_y, track_w, thumb_h, FromDIP(2));
    }

    // Floating quick-action pill (复制 | 粘贴) near selection like FinalShell
    copy_pill_rect_ = wxRect();
    paste_pill_rect_ = wxRect();
    if (has_selection_ && !dragging_) {
        auto first = std::pair(anchor_.y, anchor_.x);
        auto last = std::pair(selection_end_.y, selection_end_.x);
        if (last < first) std::swap(first, last);
        const int vis_row = first.first - (static_cast<int>(history_.size()) - scroll_offset_);
        if (vis_row >= 0 && vis_row < rows_) {
            wxFont ui_font(wxFontInfo(9).FaceName("Microsoft YaHei UI"));
            canvas.SetFont(ui_font);
            const int pill_w = FromDIP(96);
            const int pill_h = FromDIP(24);
            int px = std::clamp(pad_x_ + first.second * cell_width_, FromDIP(8), std::max(FromDIP(8), client.x - pill_w - FromDIP(12)));
            int py = pad_y_ + vis_row * cell_height_ - pill_h - FromDIP(4);
            if (py < FromDIP(4)) py = std::min(client.y - pill_h - FromDIP(4), pad_y_ + (vis_row + 1) * cell_height_ + FromDIP(4));
            wxRect bar(px, py, pill_w, pill_h);
            canvas.SetPen(wxPen(wxColour(203, 213, 225), 1));
            canvas.SetBrush(wxBrush(wxColour(248, 250, 252)));
            canvas.DrawRoundedRectangle(bar, FromDIP(4));
            canvas.DrawLine(px + pill_w / 2, py + FromDIP(4), px + pill_w / 2, py + pill_h - FromDIP(4));

            copy_pill_rect_ = wxRect(px, py, pill_w / 2, pill_h);
            paste_pill_rect_ = wxRect(px + pill_w / 2, py, pill_w / 2, pill_h);
            canvas.SetTextForeground(theme::TextPrimary());
            const auto c_ext = canvas.GetTextExtent(wxS("复制"));
            const auto p_ext = canvas.GetTextExtent(wxS("粘贴"));
            canvas.DrawText(wxS("复制"), copy_pill_rect_.x + (copy_pill_rect_.width - c_ext.x) / 2, py + (pill_h - c_ext.y) / 2);
            canvas.DrawText(wxS("粘贴"), paste_pill_rect_.x + (paste_pill_rect_.width - p_ext.x) / 2, py + (pill_h - p_ext.y) / 2);
        }
    }
}

void TerminalPanel::SendKey(VTermKey key, VTermModifier modifiers) {
    scroll_offset_ = 0; has_selection_ = false;
    vterm_keyboard_key(terminal_, key, modifiers);
    Refresh(false);
}

void TerminalPanel::Key(wxKeyEvent& event) {
    const auto code = event.GetKeyCode();
    if (event.ControlDown() && event.ShiftDown() && code == 'C') { Copy(); return; }
    if ((event.ControlDown() && event.ShiftDown() && code == 'V') || (event.ShiftDown() && code == WXK_INSERT)) { Paste(); return; }
    VTermKey key = VTERM_KEY_NONE;
    switch (code) {
        case WXK_RETURN: case WXK_NUMPAD_ENTER: key = VTERM_KEY_ENTER; break;
        case WXK_TAB: key = VTERM_KEY_TAB; break;
        case WXK_BACK: key = VTERM_KEY_BACKSPACE; break;
        case WXK_ESCAPE: key = VTERM_KEY_ESCAPE; break;
        case WXK_UP: key = VTERM_KEY_UP; break;
        case WXK_DOWN: key = VTERM_KEY_DOWN; break;
        case WXK_LEFT: key = VTERM_KEY_LEFT; break;
        case WXK_RIGHT: key = VTERM_KEY_RIGHT; break;
        case WXK_HOME: key = VTERM_KEY_HOME; break;
        case WXK_END: key = VTERM_KEY_END; break;
        case WXK_PAGEUP: key = VTERM_KEY_PAGEUP; break;
        case WXK_PAGEDOWN: key = VTERM_KEY_PAGEDOWN; break;
        case WXK_INSERT: key = VTERM_KEY_INS; break;
        case WXK_DELETE: key = VTERM_KEY_DEL; break;
        default: if (code >= WXK_F1 && code <= WXK_F12) key = static_cast<VTermKey>(VTERM_KEY_FUNCTION(code - WXK_F1 + 1));
    }
    if (key != VTERM_KEY_NONE) { SendKey(key, Modifiers(event)); return; }
    event.Skip();
}

void TerminalPanel::Character(wxKeyEvent& event) {
    const auto code = event.GetUnicodeKey();
    if (code == WXK_NONE || code == 0 || code > 0x10ffff) { event.Skip(); return; }
    scroll_offset_ = 0; has_selection_ = false;
    vterm_keyboard_unichar(terminal_, static_cast<std::uint32_t>(code), Modifiers(event));
    Refresh(false);
}

void TerminalPanel::Copy() {
    if (!has_selection_) return;
    auto first = std::pair(anchor_.y, anchor_.x);
    auto last = std::pair(selection_end_.y, selection_end_.x);
    if (last < first) std::swap(first, last);
    wxString output;
    for (int row = first.first; row <= last.first; ++row) {
        wxString line;
        const auto left = row == first.first ? first.second : 0;
        const auto right = row == last.first ? last.second : columns_ - 1;
        for (int column = left; column <= right; ++column) {
            const auto cell = Cell(row, column);
            if (IsContinuation(cell)) continue;
            line += CellText(cell);
        }
        line.Trim();
        output += line;
        if (row != last.first) output += '\n';
    }
    if (wxTheClipboard->Open()) { wxTheClipboard->SetData(new wxTextDataObject(output)); wxTheClipboard->Close(); }
}

void TerminalPanel::Paste() {
    wxTextDataObject data;
    if (!wxTheClipboard->Open()) return;
    const auto received = wxTheClipboard->GetData(data);
    wxTheClipboard->Close();
    if (!received) return;
    auto text = data.GetText();
    if (text.length() > 1024 * 1024) { wxMessageBox(wxS("粘贴内容过大"), "MapleSSH", wxOK | wxICON_WARNING, this); return; }
    if ((text.Contains("\n") || text.Contains("\r")) && wxMessageBox(wxS("内容包含多行，可能立即执行命令。确认粘贴？"), wxS("确认粘贴"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES) return;
    text.Replace("\r\n", "\n");
    vterm_keyboard_start_paste(terminal_);
    for (const auto character : text) vterm_keyboard_unichar(terminal_, character.GetValue(), VTERM_MOD_NONE);
    vterm_keyboard_end_paste(terminal_);
    scroll_offset_ = 0; Refresh(false);
}
}
