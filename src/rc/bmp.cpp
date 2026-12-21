#include "rc/bmp.h"

#include <cstring>

namespace rc {
namespace bmp {

const uint16_t windows_format_id = utils::readIntNative<uint16_t>(reinterpret_cast<const uint8_t *>("BM"));

uint64_t BitmapInfo::getExpectedPaletteByteLen() const {
    return static_cast<uint64_t>(colors_in_palette) * bytes_per_color_palette_element;
}

uint64_t BitmapInfo::getActualPaletteByteLen() const {
    return getByteLenBetweenHeadersAndPixels() - getBitmasksByteLen();
}

uint64_t BitmapInfo::getByteLenBetweenHeadersAndPixels() const {
    return static_cast<uint64_t>(pixel_data_offset) - dib_header_size - file_header_len;
}

uint8_t BitmapInfo::getBitmasksByteLen() const {
    // Only BITMAPINFOHEADER (3.1) has trailing bytes for the BITFIELDS
    // The 2.0 format doesn't have a compression field and 4.0+ has dedicated
    // fields for the masks in the header.
    ico::BitmapHeader::Version dib_version = ico::get(dib_header_size);
    switch (dib_version) {
    case ico::BitmapHeader::Version::nt3_1:
        switch (compression) {
        case Compression::BI_BITFIELDS: return 12;
        case Compression::BI_ALPHABITFIELDS: return 16;
        default: return 0;
        }
    default: return 0;
    }
}

uint64_t BitmapInfo::getMissingPaletteByteLen() const {
    if (getActualPaletteByteLen() >= getExpectedPaletteByteLen()) return 0;
    return getExpectedPaletteByteLen() - getActualPaletteByteLen();
}

uint64_t BitmapInfo::getExpectedByteLenBeforePixelData() const {
    return static_cast<uint64_t>(dib_header_size) + getBitmasksByteLen() + getExpectedPaletteByteLen();
}

uint64_t BitmapInfo::getExpectedByteLen(uint64_t file_size) const {
    return getExpectedByteLenBeforePixelData() + getPixelDataLen(file_size);
}

uint64_t BitmapInfo::getPixelDataLen(uint64_t file_size) const {
    return file_size - pixel_data_offset;
}

namespace {

void structFieldsLittleToNative(BITMAPINFOHEADER *x) {
    x->bcSize = utils::littleToNative(x->bcSize);
    x->biWidth = utils::littleToNative(x->biWidth);
    x->biHeight = utils::littleToNative(x->biHeight);
    x->biPlanes = utils::littleToNative(x->biPlanes);
    x->biBitCount = utils::littleToNative(x->biBitCount);
    x->biCompression = utils::littleToNative(x->biCompression);
    x->biSizeImage = utils::littleToNative(x->biSizeImage);
    x->biXPelsPerMeter = utils::littleToNative(x->biXPelsPerMeter);
    x->biYPelsPerMeter = utils::littleToNative(x->biYPelsPerMeter);
    x->biClrUsed = utils::littleToNative(x->biClrUsed);
    x->biClrImportant = utils::littleToNative(x->biClrImportant);
}

void structFieldsLittleToNative(BITMAPCOREHEADER *x) {
    x->bcSize = utils::littleToNative(x->bcSize);
    x->bcWidth = utils::littleToNative(x->bcWidth);
    x->bcHeight = utils::littleToNative(x->bcHeight);
    x->bcPlanes = utils::littleToNative(x->bcPlanes);
    x->bcBitCount = utils::littleToNative(x->bcBitCount);
}

ReadError readSliceResult(utils::Reader::Error err) {
    switch (err) {
    case utils::Reader::Error::Ok: return ReadError::Ok;
    case utils::Reader::Error::EndOfStream: return ReadError::UnexpectedEOF;
    case utils::Reader::Error::ReadFailed: return ReadError::ReadFailed;
    }
    return ReadError::ReadFailed;
}

} // namespace

ReadError read(utils::Reader *reader, uint64_t max_size, BitmapInfo &bitmap_info) {
    const uint8_t *file_header;
    utils::Reader::Error rerr = reader->takeArray(file_header_len, &file_header);
    if (rerr != utils::Reader::Error::Ok) {
        switch (rerr) {
        case utils::Reader::Error::EndOfStream: return ReadError::UnexpectedEOF;
        case utils::Reader::Error::ReadFailed: return ReadError::ReadFailed;
        case utils::Reader::Error::Ok: break;
        }
    }

    uint16_t id = utils::readIntNative<uint16_t>(file_header);
    if (id != windows_format_id) return ReadError::InvalidFileHeader;

    bitmap_info.pixel_data_offset = utils::readIntLittle<uint32_t>(file_header + 10);
    if (bitmap_info.pixel_data_offset > max_size) return ReadError::ImpossiblePixelDataOffset;

    rerr = reader->takeInt(bitmap_info.dib_header_size);
    if (rerr != utils::Reader::Error::Ok) return ReadError::UnexpectedEOF;
    if (bitmap_info.pixel_data_offset < file_header_len + bitmap_info.dib_header_size) return ReadError::ImpossiblePixelDataOffset;
    ico::BitmapHeader::Version dib_version = ico::get(bitmap_info.dib_header_size);
    switch (dib_version) {
    case ico::BitmapHeader::Version::nt3_1:
    case ico::BitmapHeader::Version::nt4_0:
    case ico::BitmapHeader::Version::nt5_0: {
        uint8_t dib_header_buf[sizeof(BITMAPINFOHEADER)];
        utils::writeIntLittle<uint32_t>(dib_header_buf, bitmap_info.dib_header_size);
        rerr = reader->readSliceAll(dib_header_buf + 4, sizeof(dib_header_buf) - 4);
        if (rerr != utils::Reader::Error::Ok) return readSliceResult(rerr);
        BITMAPINFOHEADER dib_header;
        std::memcpy(&dib_header, dib_header_buf, sizeof(dib_header_buf));
        structFieldsLittleToNative(&dib_header);

        uint32_t colors;
        BITMAPINFOHEADER::NumColorsInTableError nerr = dib_header.numColorsInTable(colors);
        if (nerr == BITMAPINFOHEADER::NumColorsInTableError::TooManyColorsInPalette) {
            return ReadError::TooManyColorsInPalette;
        }
        if (nerr == BITMAPINFOHEADER::NumColorsInTableError::InvalidBitsPerPixel) {
            return ReadError::InvalidBitsPerPixel;
        }
        bitmap_info.colors_in_palette = colors;
        bitmap_info.bytes_per_color_palette_element = 4;
        bitmap_info.compression = static_cast<Compression>(dib_header.biCompression);

        if (bitmap_info.getByteLenBetweenHeadersAndPixels() < bitmap_info.getBitmasksByteLen()) {
            return ReadError::MissingBitfieldMasks;
        }
        break;
    }
    case ico::BitmapHeader::Version::win2_0: {
        uint8_t dib_header_buf[sizeof(BITMAPCOREHEADER)];
        utils::writeIntLittle<uint32_t>(dib_header_buf, bitmap_info.dib_header_size);
        rerr = reader->readSliceAll(dib_header_buf + 4, sizeof(dib_header_buf) - 4);
        if (rerr != utils::Reader::Error::Ok) return readSliceResult(rerr);
        BITMAPCOREHEADER dib_header;
        std::memcpy(&dib_header, dib_header_buf, sizeof(dib_header_buf));
        structFieldsLittleToNative(&dib_header);

        // > The size of the color palette is calculated from the BitsPerPixel value.
        // > The color palette has 2, 16, 256, or 0 entries for a BitsPerPixel of
        // > 1, 4, 8, and 24, respectively.
        switch (dib_header.bcBitCount) {
        case 1:
        case 4:
        case 8:
            bitmap_info.colors_in_palette = 1u << dib_header.bcBitCount;
            break;
        case 24:
            bitmap_info.colors_in_palette = 0;
            break;
        default:
            return ReadError::InvalidBitsPerPixel;
        }
        bitmap_info.bytes_per_color_palette_element = 3;

        bitmap_info.compression = Compression::BI_RGB;
        break;
    }
    case ico::BitmapHeader::Version::unknown: return ReadError::UnknownBitmapVersion;
    }

    return ReadError::Ok;
}

BITMAPINFOHEADER::NumColorsInTableError BITMAPINFOHEADER::numColorsInTable(uint32_t &out) const {
    switch (biBitCount) {
    case 1:
    case 4:
    case 8: {
        uint32_t bit_count = biBitCount;
        if (biClrUsed == 0) {
            out = 1u << bit_count;
            return NumColorsInTableError::Ok;
        }
        uint64_t max_colors = 1ull << bit_count;
        if (biClrUsed > max_colors) {
            return NumColorsInTableError::TooManyColorsInPalette;
        }
        out = biClrUsed;
        return NumColorsInTableError::Ok;
    }
    case 16:
    case 24:
    case 32: {
        uint32_t bit_count = biBitCount;
        uint64_t max_colors = 1ull << bit_count;
        if (biClrUsed > max_colors) {
            return NumColorsInTableError::TooManyColorsInPalette;
        }
        out = biClrUsed;
        return NumColorsInTableError::Ok;
    }
    default:
        return NumColorsInTableError::InvalidBitsPerPixel;
    }
}

} // namespace bmp
} // namespace rc
