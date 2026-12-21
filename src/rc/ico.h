#pragma once

#include <cstdint>
#include <vector>

#include "rc/utils.h"

namespace rc {
namespace ico {

/// https://devblogs.microsoft.com/oldnewthing/20120720-00/?p=7083
/// https://learn.microsoft.com/en-us/previous-versions/ms997538(v=msdn.10)
/// https://learn.microsoft.com/en-us/windows/win32/menurc/newheader
/// https://learn.microsoft.com/en-us/windows/win32/menurc/resdir
/// https://learn.microsoft.com/en-us/windows/win32/menurc/localheader

enum class ReadError { Ok, OutOfMemory, InvalidHeader, InvalidImageType, ImpossibleDataSize, UnexpectedEOF, ReadFailed };

struct IconDir;

ReadError read(utils::Reader *reader, uint64_t max_size, IconDir &out);

enum class ImageType : uint16_t {
    icon = 1,
    cursor = 2,
};

struct Entry;

struct IconDir {
    ImageType image_type;
    /// Note: entries.len will always fit into a u16, since the field containing the
    /// number of images in an ico file is a u16.
    std::vector<Entry> entries;

    void deinit();

    static constexpr uint32_t res_header_byte_len = 6;

    uint32_t getResDataSize() const;

    utils::Writer::Error writeResData(utils::Writer *writer, uint16_t first_image_id) const;
};

struct Entry {
    // Icons are limited to u8 sizes, cursors can have u16,
    // so we store as u16 and truncate when needed.
    uint16_t width;
    uint16_t height;
    uint8_t num_colors;
    /// This should always be zero, but whatever value it is gets
    /// carried over so we need to store it
    uint8_t reserved;

    struct IconData {
        uint16_t color_planes;
        uint16_t bits_per_pixel;
    };
    struct CursorData {
        uint16_t hotspot_x;
        uint16_t hotspot_y;
    };
    struct TypeSpecificData {
        ImageType tag;
        union {
            IconData icon;
            CursorData cursor;
        };
    };

    TypeSpecificData type_specific_data;
    uint32_t data_size_in_bytes;
    uint32_t data_offset_from_start_of_file;

    static constexpr uint32_t res_byte_len = 14;

    utils::Writer::Error writeResData(utils::Writer *writer, uint16_t id) const;
};

enum class ImageFormat : uint8_t {
    dib,
    png,
    riff,
};

ImageFormat detect(const uint8_t *header_bytes);
bool validate(ImageFormat format, const uint8_t *header_bytes);

/// Contains only the fields of BITMAPINFOHEADER (WinGDI.h) that are both:
/// - relevant to what we need, and
/// - are shared between all versions of BITMAPINFOHEADER (V4, V5).
struct BitmapHeader {
    /// https://en.wikipedia.org/wiki/BMP_file_format#DIB_header_(bitmap_information_header)
    enum class Version : uint8_t {
        unknown,
        win2_0, // Windows 2.0 or later
        nt3_1,  // Windows NT, 3.1x or later
        nt4_0,  // Windows NT 4.0, 95 or later
        nt5_0,  // Windows NT 5.0, 98 or later
    };

    uint32_t bcSize;
    int32_t bcWidth;
    int32_t bcHeight;
    uint16_t bcPlanes;
    uint16_t bcBitCount;

    Version version() const;
};

BitmapHeader::Version get(uint32_t header_size);
constexpr uint32_t len(BitmapHeader::Version v) {
    switch (v) {
    case BitmapHeader::Version::win2_0: return 12;
    case BitmapHeader::Version::nt3_1: return 40;
    case BitmapHeader::Version::nt4_0: return 108;
    case BitmapHeader::Version::nt5_0: return 124;
    case BitmapHeader::Version::unknown: return 0;
    }
    return 0;
}
const char *nameForErrorDisplay(BitmapHeader::Version v);

} // namespace ico
} // namespace rc
