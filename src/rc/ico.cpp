#include "rc/ico.h"

#include <cstring>

namespace rc {
namespace ico {

namespace {

ReadError mapReaderError(utils::Reader::Error err) {
    switch (err) {
    case utils::Reader::Error::Ok: return ReadError::Ok;
    case utils::Reader::Error::EndOfStream: return ReadError::UnexpectedEOF;
    case utils::Reader::Error::ReadFailed: return ReadError::ReadFailed;
    }
    return ReadError::ReadFailed;
}

ReadError readInner(utils::Reader *reader, uint64_t max_size, IconDir &out) {
    uint16_t reserved;
    ReadError err = mapReaderError(reader->takeInt(reserved));
    if (err != ReadError::Ok) return err;
    if (reserved != 0) {
        return ReadError::InvalidHeader;
    }

    uint16_t image_type_value;
    err = mapReaderError(reader->takeInt(image_type_value));
    if (err != ReadError::Ok) return err;
    if (image_type_value != static_cast<uint16_t>(ImageType::icon) &&
        image_type_value != static_cast<uint16_t>(ImageType::cursor)) {
        return ReadError::InvalidImageType;
    }
    ImageType image_type = static_cast<ImageType>(image_type_value);

    uint16_t num_images;
    err = mapReaderError(reader->takeInt(num_images));
    if (err != ReadError::Ok) return err;

    // To avoid over-allocation in the case of a file that says it has way more
    // entries than it actually does, we use an ArrayList with a conservatively
    // limited initial capacity instead of allocating the entire slice at once.
    uint16_t initial_capacity = num_images < 8 ? num_images : 8;
    std::vector<Entry> entries;
    entries.reserve(initial_capacity);

    size_t i = 0;
    while (i < num_images) {
        uint8_t width;
        uint8_t height;
        uint8_t num_colors;
        uint8_t reserved_byte;
        Entry entry{};
        err = mapReaderError(reader->takeByte(width));
        if (err != ReadError::Ok) return err;
        entry.width = width;
        err = mapReaderError(reader->takeByte(height));
        if (err != ReadError::Ok) return err;
        entry.height = height;
        err = mapReaderError(reader->takeByte(num_colors));
        if (err != ReadError::Ok) return err;
        entry.num_colors = num_colors;
        err = mapReaderError(reader->takeByte(reserved_byte));
        if (err != ReadError::Ok) return err;
        entry.reserved = reserved_byte;
        switch (image_type) {
        case ImageType::icon: {
            uint16_t color_planes;
            uint16_t bits_per_pixel;
            err = mapReaderError(reader->takeInt(color_planes));
            if (err != ReadError::Ok) return err;
            err = mapReaderError(reader->takeInt(bits_per_pixel));
            if (err != ReadError::Ok) return err;
            entry.type_specific_data.tag = image_type;
            entry.type_specific_data.icon.color_planes = color_planes;
            entry.type_specific_data.icon.bits_per_pixel = bits_per_pixel;
            break;
        }
        case ImageType::cursor: {
            uint16_t hotspot_x;
            uint16_t hotspot_y;
            err = mapReaderError(reader->takeInt(hotspot_x));
            if (err != ReadError::Ok) return err;
            err = mapReaderError(reader->takeInt(hotspot_y));
            if (err != ReadError::Ok) return err;
            entry.type_specific_data.tag = image_type;
            entry.type_specific_data.cursor.hotspot_x = hotspot_x;
            entry.type_specific_data.cursor.hotspot_y = hotspot_y;
            break;
        }
        }
        err = mapReaderError(reader->takeInt(entry.data_size_in_bytes));
        if (err != ReadError::Ok) return err;
        err = mapReaderError(reader->takeInt(entry.data_offset_from_start_of_file));
        if (err != ReadError::Ok) return err;
        // Validate that the offset/data size is feasible
        if (static_cast<uint64_t>(entry.data_offset_from_start_of_file) + entry.data_size_in_bytes > max_size) {
            return ReadError::ImpossibleDataSize;
        }
        // and that the data size is large enough for at least the header of an image
        // Note: This avoids needing to deal with a miscompilation from the Win32 RC
        //       compiler when the data size of an image is specified as zero but there
        //       is data to-be-read at the offset. The Win32 RC compiler will output
        //       an ICON/CURSOR resource with a bogus size in its header but with no actual
        //       data bytes in it, leading to an invalid .res. Similarly, if, for example,
        //       there is valid PNG data at the image's offset, but the size is specified
        //       as fewer bytes than the PNG header, then the Win32 RC compiler will still
        //       treat it as a PNG (e.g. unconditionally set num_planes to 1) but the data
        //       of the resource will only be 1 byte so treating it as a PNG doesn't make
        //       sense (especially not when you have to read past the data size to determine
        //       that it's a PNG).
        if (entry.data_size_in_bytes < 16) {
            return ReadError::ImpossibleDataSize;
        }
        entries.push_back(entry);
        i += 1;
    }

    out.image_type = image_type;
    out.entries = std::move(entries);
    return ReadError::Ok;
}

const uint32_t riff_header = utils::readIntNative<uint32_t>(reinterpret_cast<const uint8_t *>("RIFF"));
const uint64_t png_signature = utils::readIntNative<uint64_t>(
    reinterpret_cast<const uint8_t *>("\x89PNG\r\n\x1a\n"));
const uint32_t ihdr_code = utils::readIntNative<uint32_t>(reinterpret_cast<const uint8_t *>("IHDR"));
const uint32_t acon_form_type = utils::readIntNative<uint32_t>(reinterpret_cast<const uint8_t *>("ACON"));

} // namespace

ReadError read(utils::Reader *reader, uint64_t max_size, IconDir &out) {
    return readInner(reader, max_size, out);
}

void IconDir::deinit() {
    entries.clear();
}

uint32_t IconDir::getResDataSize() const {
    // maxInt(u16) * Entry.res_byte_len = 917,490 which is well within the u32 range.
    // Note: self.entries.len is limited to maxInt(u16)
    return static_cast<uint32_t>(IconDir::res_header_byte_len + entries.size() * Entry::res_byte_len);
}

utils::Writer::Error IconDir::writeResData(utils::Writer *writer, uint16_t first_image_id) const {
    utils::Writer::Error err = writer->writeInt<uint16_t>(0);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeInt<uint16_t>(static_cast<uint16_t>(image_type));
    if (err != utils::Writer::Error::Ok) return err;
    // We know that entries.len must fit into a u16
    err = writer->writeInt<uint16_t>(static_cast<uint16_t>(entries.size()));
    if (err != utils::Writer::Error::Ok) return err;

    uint16_t image_id = first_image_id;
    for (const Entry &entry : entries) {
        err = entry.writeResData(writer, image_id);
        if (err != utils::Writer::Error::Ok) return err;
        image_id += 1;
    }
    return utils::Writer::Error::Ok;
}

utils::Writer::Error Entry::writeResData(utils::Writer *writer, uint16_t id) const {
    utils::Writer::Error err = utils::Writer::Error::Ok;
    switch (type_specific_data.tag) {
    case ImageType::icon: {
        IconData icon_data = type_specific_data.icon;
        err = writer->writeInt<uint8_t>(static_cast<uint8_t>(width));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint8_t>(static_cast<uint8_t>(height));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint8_t>(num_colors);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint8_t>(reserved);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint16_t>(icon_data.color_planes);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint16_t>(icon_data.bits_per_pixel);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint32_t>(data_size_in_bytes);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case ImageType::cursor: {
        CursorData cursor_data = type_specific_data.cursor;
        err = writer->writeInt<uint16_t>(width);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint16_t>(height);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint16_t>(cursor_data.hotspot_x);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint16_t>(cursor_data.hotspot_y);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeInt<uint32_t>(static_cast<uint32_t>(data_size_in_bytes + 4));
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    }
    err = writer->writeInt<uint16_t>(id);
    if (err != utils::Writer::Error::Ok) return err;
    return utils::Writer::Error::Ok;
}

ImageFormat detect(const uint8_t *header_bytes) {
    if (utils::readIntNative<uint32_t>(header_bytes) == riff_header) return ImageFormat::riff;
    if (utils::readIntNative<uint64_t>(header_bytes) == png_signature) return ImageFormat::png;
    return ImageFormat::dib;
}

bool validate(ImageFormat format, const uint8_t *header_bytes) {
    switch (format) {
    case ImageFormat::png:
        return utils::readIntNative<uint32_t>(header_bytes + 12) == ihdr_code;
    case ImageFormat::riff:
        return utils::readIntNative<uint32_t>(header_bytes + 8) == acon_form_type;
    case ImageFormat::dib:
        return true;
    }
    return false;
}

BitmapHeader::Version BitmapHeader::version() const {
    return get(bcSize);
}

BitmapHeader::Version get(uint32_t header_size) {
    switch (header_size) {
    case 12: return BitmapHeader::Version::win2_0;
    case 40: return BitmapHeader::Version::nt3_1;
    case 108: return BitmapHeader::Version::nt4_0;
    case 124: return BitmapHeader::Version::nt5_0;
    default: return BitmapHeader::Version::unknown;
    }
}

const char *nameForErrorDisplay(BitmapHeader::Version v) {
    switch (v) {
    case BitmapHeader::Version::unknown: return "unknown";
    case BitmapHeader::Version::win2_0: return "Windows 2.0 (BITMAPCOREHEADER)";
    case BitmapHeader::Version::nt3_1: return "Windows NT, 3.1x (BITMAPINFOHEADER)";
    case BitmapHeader::Version::nt4_0: return "Windows NT 4.0, 95 (BITMAPV4HEADER)";
    case BitmapHeader::Version::nt5_0: return "Windows NT 5.0, 98 (BITMAPV5HEADER)";
    }
    return "unknown";
}

} // namespace ico
} // namespace rc
