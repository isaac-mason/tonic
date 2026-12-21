#include "test.h"

#include <string_view>

#include "rc/bmp.h"
#include "rc/ico.h"

using rc::bmp::BitmapInfo;
using rc::bmp::ReadError;
using rc::bmp::file_header_len;
using rc::utils::Reader;

TEST("read") {
    uint8_t bmp_data[] = {0x42, 0x4D, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x12, 0x0B, 0x00, 0x00, 0x12, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x7F, 0x00, 0x00, 0x00, 0x00};
    std::string_view view(reinterpret_cast<const char *>(bmp_data), sizeof(bmp_data));
    Reader fbs = Reader::fixed(view);

    {
        BitmapInfo bitmap;
        EXPECT_EQ(ReadError::Ok, rc::bmp::read(&fbs, sizeof(bmp_data), bitmap));
        EXPECT_EQ(static_cast<uint32_t>(rc::ico::len(rc::ico::BitmapHeader::Version::nt3_1)), bitmap.dib_header_size);
    }

    {
        fbs.seek = 0;
        bmp_data[file_header_len] = 11;
        BitmapInfo bitmap;
        EXPECT_EQ(ReadError::UnknownBitmapVersion, rc::bmp::read(&fbs, sizeof(bmp_data), bitmap));

        // restore
        bmp_data[file_header_len] = static_cast<uint8_t>(rc::ico::len(rc::ico::BitmapHeader::Version::nt3_1));
    }

    {
        fbs.seek = 0;
        bmp_data[0] = 'b';
        BitmapInfo bitmap;
        EXPECT_EQ(ReadError::InvalidFileHeader, rc::bmp::read(&fbs, sizeof(bmp_data), bitmap));

        // restore
        bmp_data[0] = 'B';
    }

    {
        const size_t cutoff_len = file_header_len + rc::ico::len(rc::ico::BitmapHeader::Version::nt3_1) - 1;
        std::string_view cutoff_view(reinterpret_cast<const char *>(bmp_data), cutoff_len);
        Reader dib_cutoff_fbs = Reader::fixed(cutoff_view);
        BitmapInfo bitmap;
        EXPECT_EQ(ReadError::UnexpectedEOF, rc::bmp::read(&dib_cutoff_fbs, sizeof(bmp_data), bitmap));
    }

    {
        const size_t cutoff_len = file_header_len - 1;
        std::string_view cutoff_view(reinterpret_cast<const char *>(bmp_data), cutoff_len);
        Reader bmp_cutoff_fbs = Reader::fixed(cutoff_view);
        BitmapInfo bitmap;
        EXPECT_EQ(ReadError::UnexpectedEOF, rc::bmp::read(&bmp_cutoff_fbs, sizeof(bmp_data), bitmap));
    }
}
