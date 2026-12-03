// Build explicitly with --target maplessh_icon_export, then pass an output directory.
// Copy the generated maple.ico to resources/ before rebuilding MapleSSH.
#include "ui_theme.hpp"
#include <wx/init.h>
#include <wx/mstream.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: maplessh_icon_export <output-directory>\n";
        return 1;
    }
    wxInitializer wx;
    if (!wx.IsOk()) return 1;
    wxInitAllImageHandlers();
    const auto directory = std::filesystem::path(argv[1]);
    std::filesystem::create_directories(directory);
    constexpr std::array sizes{16, 20, 24, 32, 40, 48, 64, 96, 128, 256};
    std::vector<std::vector<unsigned char>> frames;
    for (const auto size : sizes) {
        const auto image = maple::theme::RenderIcon(maple::theme::UiIcon::MapleLogo, size).ConvertToImage();
        wxMemoryOutputStream png;
        if (!image.SaveFile(png, wxBITMAP_TYPE_PNG)) return 1;
        auto& bytes = frames.emplace_back(png.GetSize());
        png.CopyTo(bytes.data(), bytes.size());
        std::ofstream preview(directory / ("maple-" + std::to_string(size) + ".png"), std::ios::binary);
        preview.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!preview) return 1;
    }
    std::ofstream ico(directory / "maple.ico", std::ios::binary);
    auto word = [&](std::uint16_t value) {
        ico.put(static_cast<char>(value & 0xff));
        ico.put(static_cast<char>((value >> 8) & 0xff));
    };
    auto dword = [&](std::uint32_t value) {
        word(static_cast<std::uint16_t>(value));
        word(static_cast<std::uint16_t>(value >> 16));
    };
    word(0); word(1); word(static_cast<std::uint16_t>(sizes.size()));
    std::uint32_t offset = 6 + 16 * static_cast<std::uint32_t>(sizes.size());
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const char dimension = sizes[i] == 256 ? 0 : static_cast<char>(sizes[i]);
        ico.put(dimension); ico.put(dimension); ico.put(0); ico.put(0);
        word(1); word(32);
        dword(static_cast<std::uint32_t>(frames[i].size())); dword(offset);
        offset += static_cast<std::uint32_t>(frames[i].size());
    }
    for (const auto& bytes : frames) {
        ico.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    return ico ? 0 : 1;
}
