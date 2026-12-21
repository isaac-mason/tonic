#pragma once

#include <cstddef>
#include <cstdint>

#include "rc/ico.h"
#include "rc/utils.h"

namespace rc {
namespace bmp {

/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfoheader
/// https://learn.microsoft.com/en-us/previous-versions//dd183376(v=vs.85)
/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfo
/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapcoreheader
/// https://archive.org/details/mac_Graphics_File_Formats_Second_Edition_1996/page/n607/mode/2up
/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapv5header
///
/// Notes:
/// - The Microsoft documentation is incredibly unclear about the color table when the
///   bit depth is >= 16.
///   + For bit depth 24 it says "the bmiColors member of BITMAPINFO is NULL" but also
///     says "the bmiColors color table is used for optimizing colors used on palette-based
///     devices, and must contain the number of entries specified by the bV5ClrUsed member"
///   + For bit depth 16 and 32, it seems to imply that if the compression is BI_BITFIELDS
///     or BI_ALPHABITFIELDS, then the color table *only* consists of the bit masks, but
///     doesn't really say this outright and the Wikipedia article seems to disagree
///   For the purposes of this implementation, color tables can always be present for any
///   bit depth and compression, and the color table follows the header + any optional
///   bit mask fields dictated by the specified compression.

extern const uint16_t windows_format_id;
constexpr size_t file_header_len = 14;

enum class ReadError {
    Ok,
    ReadFailed,
    UnexpectedEOF,
    InvalidFileHeader,
    ImpossiblePixelDataOffset,
    UnknownBitmapVersion,
    InvalidBitsPerPixel,
    TooManyColorsInPalette,
    MissingBitfieldMasks,
};

enum class Compression : uint32_t;

struct BitmapInfo {
    uint32_t dib_header_size;
    /// Contains the interpreted number of colors in the palette (e.g.
    /// if the field's value is zero and the bit depth is <= 8, this
    /// will contain the maximum number of colors for the bit depth
    /// rather than the field's value directly).
    uint32_t colors_in_palette;
    uint8_t bytes_per_color_palette_element;
    uint32_t pixel_data_offset;
    Compression compression;

    uint64_t getExpectedPaletteByteLen() const;
    uint64_t getActualPaletteByteLen() const;
    uint64_t getByteLenBetweenHeadersAndPixels() const;
    uint8_t getBitmasksByteLen() const;
    uint64_t getMissingPaletteByteLen() const;
    /// Returns the full byte len of the DIB header + optional bitmasks + color palette
    uint64_t getExpectedByteLenBeforePixelData() const;
    /// Returns the full expected byte len
    uint64_t getExpectedByteLen(uint64_t file_size) const;
    uint64_t getPixelDataLen(uint64_t file_size) const;
};

ReadError read(utils::Reader *reader, uint64_t max_size, BitmapInfo &bitmap_info);

/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapcoreheader
struct BITMAPCOREHEADER {
    uint32_t bcSize;
    uint16_t bcWidth;
    uint16_t bcHeight;
    uint16_t bcPlanes;
    uint16_t bcBitCount;
};

/// https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfoheader
struct BITMAPINFOHEADER {
    enum class NumColorsInTableError { Ok, TooManyColorsInPalette, InvalidBitsPerPixel };

    uint32_t bcSize;
    int32_t biWidth;
    int32_t biHeight;
    uint16_t biPlanes;
    uint16_t biBitCount;
    uint32_t biCompression;
    uint32_t biSizeImage;
    int32_t biXPelsPerMeter;
    int32_t biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;

    /// Returns error.TooManyColorsInPalette if the number of colors specified
    /// exceeds the number of possible colors referenced in the pixel data (i.e.
    /// if 1 bit is used per pixel, then the color table can't have more than 2 colors
    /// since any more couldn't possibly be indexed in the pixel data)
    ///
    /// Returns error.InvalidBitsPerPixel if the bit depth is not 1, 4, 8, 16, 24, or 32.
    NumColorsInTableError numColorsInTable(uint32_t &out) const;
};

enum class Compression : uint32_t {
    BI_RGB = 0,
    BI_RLE8 = 1,
    BI_RLE4 = 2,
    BI_BITFIELDS = 3,
    BI_JPEG = 4,
    BI_PNG = 5,
    BI_ALPHABITFIELDS = 6,
    BI_CMYK = 11,
    BI_CMYKRLE8 = 12,
    BI_CMYKRLE4 = 13,
};

} // namespace bmp
} // namespace rc
