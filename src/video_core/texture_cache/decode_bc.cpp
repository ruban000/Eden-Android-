// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <bc_decoder.h>

#include "common/common_types.h"
#include "video_core/texture_cache/decode_bc.h"

namespace VideoCommon {

namespace {
constexpr u32 BLOCK_SIZE = 4;

using VideoCore::Surface::PixelFormat;

constexpr bool IsSigned(PixelFormat pixel_format) {
    switch (pixel_format) {
    case PixelFormat::BC4_SNORM:
    case PixelFormat::BC4_UNORM:
    case PixelFormat::BC5_SNORM:
    case PixelFormat::BC5_UNORM:
    case PixelFormat::BC6H_SFLOAT:
    case PixelFormat::BC6H_UFLOAT:
        return true;
    default:
        return false;
    }
}

constexpr u32 BlockSize(PixelFormat pixel_format) {
    switch (pixel_format) {
    case PixelFormat::BC1_RGBA_SRGB:
    case PixelFormat::BC1_RGBA_UNORM:
    case PixelFormat::BC4_SNORM:
    case PixelFormat::BC4_UNORM:
    case PixelFormat::ETC2_RGB_UNORM:
    case PixelFormat::ETC2_RGB_SRGB:
    case PixelFormat::ETC2_RGB_PTA_UNORM:
    case PixelFormat::ETC2_RGB_PTA_SRGB:
    case PixelFormat::EAC_R11_UNORM:
    case PixelFormat::EAC_R11_SNORM:
        return 8;
    default:
        return 16;
    }
}
} // Anonymous namespace

u32 ConvertedBytesPerBlock(VideoCore::Surface::PixelFormat pixel_format) {
    switch (pixel_format) {
    case PixelFormat::BC4_SNORM:
    case PixelFormat::BC4_UNORM:
        return 1;
    case PixelFormat::BC5_SNORM:
    case PixelFormat::BC5_UNORM:
        return 2;
    case PixelFormat::BC6H_SFLOAT:
    case PixelFormat::BC6H_UFLOAT:
        return 8;
    case PixelFormat::EAC_R11_UNORM:
    case PixelFormat::EAC_R11_SNORM:
        return 1;
    case PixelFormat::EAC_R11G11_UNORM:
    case PixelFormat::EAC_R11G11_SNORM:
        return 2;
    default:
        return 4;
    }
}

template <auto decompress, PixelFormat pixel_format>
void DecompressBlocks(std::span<const u8> input, std::span<u8> output, BufferImageCopy& copy,
                      bool is_signed = false) {
    const u32 out_bpp = ConvertedBytesPerBlock(pixel_format);
    const u32 block_size = BlockSize(pixel_format);
    const u32 width = copy.image_extent.width;
    const u32 height = copy.image_extent.height * copy.image_subresource.num_layers;
    const u32 depth = copy.image_extent.depth;
    const u32 block_width = (std::min)(width, BLOCK_SIZE);
    const u32 block_height = (std::min)(height, BLOCK_SIZE);
    const u32 pitch = width * out_bpp;
    size_t input_offset = 0;
    size_t output_offset = 0;
    for (u32 slice = 0; slice < depth; ++slice) {
        for (u32 y = 0; y < height; y += block_height) {
            size_t src_offset = input_offset;
            size_t dst_offset = output_offset;
            for (u32 x = 0; x < width; x += block_width) {
                const u8* src = input.data() + src_offset;
                u8* const dst = output.data() + dst_offset;
                if constexpr (IsSigned(pixel_format)) {
                    decompress(src, dst, x, y, width, height, is_signed);
                } else {
                    decompress(src, dst, x, y, width, height);
                }
                src_offset += block_size;
                dst_offset += block_width * out_bpp;
            }
            input_offset += copy.buffer_row_length * block_size / block_width;
            output_offset += block_height * pitch;
        }
    }
}

void DecompressBCn(std::span<const u8> input, std::span<u8> output, BufferImageCopy& copy,
                   VideoCore::Surface::PixelFormat pixel_format) {
    switch (pixel_format) {
    case PixelFormat::BC1_RGBA_UNORM:
    case PixelFormat::BC1_RGBA_SRGB:
        DecompressBlocks<bcn::DecodeBc1, PixelFormat::BC1_RGBA_UNORM>(input, output, copy);
        break;
    case PixelFormat::BC2_UNORM:
    case PixelFormat::BC2_SRGB:
        DecompressBlocks<bcn::DecodeBc2, PixelFormat::BC2_UNORM>(input, output, copy);
        break;
    case PixelFormat::BC3_UNORM:
    case PixelFormat::BC3_SRGB:
        DecompressBlocks<bcn::DecodeBc3, PixelFormat::BC3_UNORM>(input, output, copy);
        break;
    case PixelFormat::BC4_SNORM:
    case PixelFormat::BC4_UNORM:
        DecompressBlocks<bcn::DecodeBc4, PixelFormat::BC4_UNORM>(
            input, output, copy, pixel_format == PixelFormat::BC4_SNORM);
        break;
    case PixelFormat::BC5_SNORM:
    case PixelFormat::BC5_UNORM:
        DecompressBlocks<bcn::DecodeBc5, PixelFormat::BC5_UNORM>(
            input, output, copy, pixel_format == PixelFormat::BC5_SNORM);
        break;
    case PixelFormat::BC6H_SFLOAT:
    case PixelFormat::BC6H_UFLOAT:
        DecompressBlocks<bcn::DecodeBc6, PixelFormat::BC6H_UFLOAT>(
            input, output, copy, pixel_format == PixelFormat::BC6H_SFLOAT);
        break;
    case PixelFormat::BC7_SRGB:
    case PixelFormat::BC7_UNORM:
        DecompressBlocks<bcn::DecodeBc7, PixelFormat::BC7_UNORM>(input, output, copy);
        break;
    default:
        LOG_WARNING(HW_GPU, "Unimplemented BCn decompression {}", pixel_format);
    }
}

namespace {
// ETC2 and EAC as the Khronos Data Format Specification describes them. Texels are numbered down
// each column (texel x * 4 + y), and every block is big-endian.

constexpr std::array<std::array<int, 2>, 8> ETC1_MODIFIERS{
    {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}}};
constexpr std::array<int, 8> ETC2_DISTANCES{3, 6, 11, 16, 23, 32, 41, 64};
constexpr std::array<std::array<int, 8>, 16> EAC_MODIFIERS{{{-3, -6, -9, -15, 2, 5, 8, 14},
                                                            {-3, -7, -10, -13, 2, 6, 9, 12},
                                                            {-2, -5, -8, -13, 1, 4, 7, 12},
                                                            {-2, -4, -6, -13, 1, 3, 5, 12},
                                                            {-3, -6, -8, -12, 2, 5, 7, 11},
                                                            {-3, -7, -9, -11, 2, 6, 8, 10},
                                                            {-4, -7, -8, -11, 3, 6, 7, 10},
                                                            {-3, -5, -8, -11, 2, 4, 7, 10},
                                                            {-2, -6, -8, -10, 1, 5, 7, 9},
                                                            {-2, -5, -8, -10, 1, 4, 7, 9},
                                                            {-2, -4, -8, -10, 1, 3, 7, 9},
                                                            {-2, -5, -7, -10, 1, 4, 6, 9},
                                                            {-3, -4, -7, -10, 2, 3, 6, 9},
                                                            {-1, -2, -3, -10, 0, 1, 2, 9},
                                                            {-4, -6, -8, -9, 3, 5, 7, 8},
                                                            {-3, -5, -7, -9, 2, 4, 6, 8}}};

constexpr int Clamp255(int v) {
    return std::clamp(v, 0, 255);
}
constexpr int Extend4(int v) {
    return (v << 4) | v;
}
constexpr int Extend5(int v) {
    return (v << 3) | (v >> 2);
}
constexpr int Extend6(int v) {
    return (v << 2) | (v >> 4);
}
constexpr int Extend7(int v) {
    return (v << 1) | (v >> 6);
}
constexpr int SignExtend3(int v) {
    return (v & 4) != 0 ? v - 8 : v;
}

/// Decodes an ETC2 RGB block into 16 RGBA texels (row-major, 4 bytes each). With punch_through
/// the "differential" bit is the opaque bit instead (RGB8A1).
void DecodeEtc2Rgb(const u8* b, std::array<std::array<u8, 4>, 16>& out, bool punch_through) {
    const bool diff = punch_through || (b[3] & 2) != 0;
    const bool opaque = !punch_through || (b[3] & 2) != 0;
    const bool flip = (b[3] & 1) != 0;
    const u32 msb = (u32{b[4]} << 8) | b[5];
    const u32 lsb = (u32{b[6]} << 8) | b[7];
    const auto index = [&](u32 i) { return (((msb >> i) & 1) << 1) | ((lsb >> i) & 1); };
    const auto put = [&](u32 x, u32 y, int r, int g, int bl, int a) {
        out[y * 4 + x] = {static_cast<u8>(Clamp255(r)), static_cast<u8>(Clamp255(g)),
                          static_cast<u8>(Clamp255(bl)), static_cast<u8>(a)};
    };

    std::array<std::array<int, 3>, 2> base{};
    if (!diff) {
        base[0] = {Extend4(b[0] >> 4), Extend4(b[1] >> 4), Extend4(b[2] >> 4)};
        base[1] = {Extend4(b[0] & 0xF), Extend4(b[1] & 0xF), Extend4(b[2] & 0xF)};
    } else {
        const int r = b[0] >> 3, g = b[1] >> 3, bl = b[2] >> 3;
        const int r2 = r + SignExtend3(b[0] & 7);
        const int g2 = g + SignExtend3(b[1] & 7);
        const int b2 = bl + SignExtend3(b[2] & 7);
        if (r2 < 0 || r2 > 31) {
            // T mode
            const std::array<int, 3> c1{Extend4((((b[0] >> 3) & 3) << 2) | (b[0] & 3)),
                                        Extend4(b[1] >> 4), Extend4(b[1] & 0xF)};
            const std::array<int, 3> c2{Extend4(b[2] >> 4), Extend4(b[2] & 0xF),
                                        Extend4(b[3] >> 4)};
            const int d = ETC2_DISTANCES[(((b[3] >> 2) & 3) << 1) | (b[3] & 1)];
            const std::array<std::array<int, 3>, 4> paint{
                {c1, {c2[0] + d, c2[1] + d, c2[2] + d}, c2, {c2[0] - d, c2[1] - d, c2[2] - d}}};
            for (u32 i = 0; i < 16; ++i) {
                const u32 idx = index(i);
                if (!opaque && idx == 2) {
                    put(i / 4, i % 4, 0, 0, 0, 0);
                } else {
                    put(i / 4, i % 4, paint[idx][0], paint[idx][1], paint[idx][2], 255);
                }
            }
            return;
        }
        if (g2 < 0 || g2 > 31) {
            // H mode
            const std::array<int, 3> c1{Extend4((b[0] >> 3) & 0xF),
                                        Extend4(((b[0] & 7) << 1) | ((b[1] >> 4) & 1)),
                                        Extend4((b[1] & 8) | ((b[1] & 3) << 1) | (b[2] >> 7))};
            const std::array<int, 3> c2{Extend4((b[2] >> 3) & 0xF),
                                        Extend4(((b[2] & 7) << 1) | (b[3] >> 7)),
                                        Extend4((b[3] >> 3) & 0xF)};
            const int v1 = (c1[0] << 16) | (c1[1] << 8) | c1[2];
            const int v2 = (c2[0] << 16) | (c2[1] << 8) | c2[2];
            const int d = ETC2_DISTANCES[(b[3] & 4) | ((b[3] & 1) << 1) | (v1 >= v2 ? 1 : 0)];
            const std::array<std::array<int, 3>, 4> paint{{{c1[0] + d, c1[1] + d, c1[2] + d},
                                                           {c1[0] - d, c1[1] - d, c1[2] - d},
                                                           {c2[0] + d, c2[1] + d, c2[2] + d},
                                                           {c2[0] - d, c2[1] - d, c2[2] - d}}};
            for (u32 i = 0; i < 16; ++i) {
                const u32 idx = index(i);
                if (!opaque && idx == 2) {
                    put(i / 4, i % 4, 0, 0, 0, 0);
                } else {
                    put(i / 4, i % 4, paint[idx][0], paint[idx][1], paint[idx][2], 255);
                }
            }
            return;
        }
        if (b2 < 0 || b2 > 31) {
            // Planar mode, always opaque
            const int ro = Extend6((b[0] >> 1) & 0x3F);
            const int go = Extend7(((b[0] & 1) << 6) | ((b[1] >> 1) & 0x3F));
            const int bo =
                Extend6(((b[1] & 1) << 5) | (b[2] & 0x18) | ((b[2] & 3) << 1) | (b[3] >> 7));
            const int rh = Extend6((((b[3] >> 2) & 0x1F) << 1) | (b[3] & 1));
            const int gh = Extend7(b[4] >> 1);
            const int bh = Extend6(((b[4] & 1) << 5) | (b[5] >> 3));
            const int rv = Extend6(((b[5] & 7) << 3) | (b[6] >> 5));
            const int gv = Extend7(((b[6] & 0x1F) << 2) | (b[7] >> 6));
            const int bv = Extend6(b[7] & 0x3F);
            for (int y = 0; y < 4; ++y) {
                for (int x = 0; x < 4; ++x) {
                    put(x, y, (x * (rh - ro) + y * (rv - ro) + 4 * ro + 2) >> 2,
                        (x * (gh - go) + y * (gv - go) + 4 * go + 2) >> 2,
                        (x * (bh - bo) + y * (bv - bo) + 4 * bo + 2) >> 2, 255);
                }
            }
            return;
        }
        base[0] = {Extend5(r), Extend5(g), Extend5(bl)};
        base[1] = {Extend5(r2), Extend5(g2), Extend5(b2)};
    }
    const std::array<int, 2> tables{b[3] >> 5, (b[3] >> 2) & 7};
    for (u32 i = 0; i < 16; ++i) {
        const u32 x = i / 4, y = i % 4;
        const u32 sub = flip ? (y >= 2 ? 1 : 0) : (x >= 2 ? 1 : 0);
        const u32 idx = index(i);
        if (!opaque && idx == 2) {
            put(x, y, 0, 0, 0, 0);
            continue;
        }
        const auto& mods = ETC1_MODIFIERS[tables[sub]];
        int m = (idx & 1) != 0 ? mods[1] : mods[0];
        if ((idx & 2) != 0) {
            m = -m;
        }
        if (!opaque && idx == 0) {
            m = 0;
        }
        const auto& c = base[sub];
        put(x, y, c[0] + m, c[1] + m, c[2] + m, 255);
    }
}

u64 ReadBe64(const u8* b) {
    u64 v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | b[i];
    }
    return v;
}

/// The 8-bit EAC alpha of an ETC2 RGBA block, one value per texel (row-major)
void DecodeEacAlpha(const u8* b, std::array<u8, 16>& out) {
    const u64 bits = ReadBe64(b);
    const int base = b[0];
    const int mult = b[1] >> 4;
    const auto& mods = EAC_MODIFIERS[b[1] & 0xF];
    for (u32 i = 0; i < 16; ++i) {
        const u32 idx = static_cast<u32>((bits >> (45 - 3 * i)) & 7);
        out[(i % 4) * 4 + i / 4] = static_cast<u8>(Clamp255(base + mods[idx] * mult));
    }
}

/// An 11-bit EAC channel as an 8-bit unorm or snorm value per texel (row-major)
void DecodeEac11(const u8* b, std::array<u8, 16>& out, bool is_signed) {
    const u64 bits = ReadBe64(b);
    const int mult = b[1] >> 4;
    const auto& mods = EAC_MODIFIERS[b[1] & 0xF];
    for (u32 i = 0; i < 16; ++i) {
        const u32 idx = static_cast<u32>((bits >> (45 - 3 * i)) & 7);
        const int m = mult == 0 ? mods[idx] : mods[idx] * mult * 8;
        u8 value;
        if (is_signed) {
            const int base = (std::max)(static_cast<int>(static_cast<s8>(b[0])), -127);
            const int v = std::clamp(base * 8 + m, -1023, 1023);
            value = static_cast<u8>(static_cast<s8>((v * 127 + (v >= 0 ? 511 : -511)) / 1023));
        } else {
            const int v = std::clamp(b[0] * 8 + 4 + m, 0, 2047);
            value = static_cast<u8>((v * 255 + 1023) / 2047);
        }
        out[(i % 4) * 4 + i / 4] = value;
    }
}
} // Anonymous namespace

void DecompressEtc2(std::span<const u8> input, std::span<u8> output, BufferImageCopy& copy,
                    VideoCore::Surface::PixelFormat pixel_format) {
    const u32 out_bpp = ConvertedBytesPerBlock(pixel_format);
    const u32 block_size = BlockSize(pixel_format);
    const u32 width = copy.image_extent.width;
    const u32 height = copy.image_extent.height * copy.image_subresource.num_layers;
    const u32 depth = copy.image_extent.depth;
    const u32 blocks_x = (copy.buffer_row_length + 3) / 4;
    const u32 blocks_y = (height + 3) / 4;
    const bool punch_through = pixel_format == PixelFormat::ETC2_RGB_PTA_UNORM ||
                               pixel_format == PixelFormat::ETC2_RGB_PTA_SRGB;
    const bool has_alpha =
        pixel_format == PixelFormat::ETC2_RGBA_UNORM || pixel_format == PixelFormat::ETC2_RGBA_SRGB;
    const bool is_signed =
        pixel_format == PixelFormat::EAC_R11_SNORM || pixel_format == PixelFormat::EAC_R11G11_SNORM;
    const size_t pitch = static_cast<size_t>(width) * out_bpp;
    size_t input_offset = 0;
    for (u32 slice = 0; slice < depth; ++slice) {
        u8* const slice_out = output.data() + static_cast<size_t>(slice) * pitch * height;
        for (u32 by = 0; by < blocks_y; ++by) {
            for (u32 bx = 0; bx < blocks_x; ++bx) {
                const u8* src = input.data() + input_offset;
                input_offset += block_size;
                std::array<std::array<u8, 4>, 16> texels{};
                if (out_bpp == 4) {
                    DecodeEtc2Rgb(src + (has_alpha ? 8 : 0), texels, punch_through);
                    if (has_alpha) {
                        std::array<u8, 16> alpha;
                        DecodeEacAlpha(src, alpha);
                        for (u32 i = 0; i < 16; ++i) {
                            texels[i][3] = alpha[i];
                        }
                    }
                } else {
                    for (u32 c = 0; c < out_bpp; ++c) {
                        std::array<u8, 16> channel;
                        DecodeEac11(src + 8 * c, channel, is_signed);
                        for (u32 i = 0; i < 16; ++i) {
                            texels[i][c] = channel[i];
                        }
                    }
                }
                for (u32 y = 0; y < 4; ++y) {
                    const u32 py = by * 4 + y;
                    if (py >= height) {
                        break;
                    }
                    for (u32 x = 0; x < 4; ++x) {
                        const u32 px = bx * 4 + x;
                        if (px >= width) {
                            break;
                        }
                        std::memcpy(slice_out + py * pitch + static_cast<size_t>(px) * out_bpp,
                                    texels[y * 4 + x].data(), out_bpp);
                    }
                }
            }
        }
    }
}

} // namespace VideoCommon
