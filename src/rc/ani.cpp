#include "rc/ani.h"

#include <cstring>

namespace rc {
namespace ani {

namespace {

const uint32_t AF_ICON = 1;

/// From Microsoft Multimedia Data Standards Update April 15, 1994
struct ANIHEADER {
    uint32_t cbSizeof;
    uint32_t cFrames;
    uint32_t cSteps;
    uint32_t cx;
    uint32_t cy;
    uint32_t cBitCount;
    uint32_t cPlanes;
    uint32_t jifRate;
    uint32_t flags;
};

enum class GetAniheaderFlagsError { Ok, InvalidFormat, ReadFailed, EndOfStream };

GetAniheaderFlagsError mapReaderError(utils::Reader::Error err) {
    switch (err) {
    case utils::Reader::Error::Ok: return GetAniheaderFlagsError::Ok;
    case utils::Reader::Error::ReadFailed: return GetAniheaderFlagsError::ReadFailed;
    case utils::Reader::Error::EndOfStream: return GetAniheaderFlagsError::EndOfStream;
    }
    return GetAniheaderFlagsError::ReadFailed;
}

GetAniheaderFlagsError getAniheaderFlags(utils::Reader *reader, uint32_t &out) {
    const uint8_t *riff_header;
    GetAniheaderFlagsError err = mapReaderError(reader->takeArray(4, &riff_header));
    if (err != GetAniheaderFlagsError::Ok) return err;
    if (std::memcmp(riff_header, "RIFF", 4) != 0) return GetAniheaderFlagsError::InvalidFormat;

    uint32_t riff_size;
    err = mapReaderError(reader->takeInt(riff_size)); // size of RIFF chunk
    if (err != GetAniheaderFlagsError::Ok) return err;

    const uint8_t *form_type;
    err = mapReaderError(reader->takeArray(4, &form_type));
    if (err != GetAniheaderFlagsError::Ok) return err;
    if (std::memcmp(form_type, "ACON", 4) != 0) return GetAniheaderFlagsError::InvalidFormat;

    while (true) {
        const uint8_t *chunk_id;
        err = mapReaderError(reader->takeArray(4, &chunk_id));
        if (err != GetAniheaderFlagsError::Ok) return err;
        uint32_t chunk_len;
        err = mapReaderError(reader->takeInt(chunk_len));
        if (err != GetAniheaderFlagsError::Ok) return err;
        if (std::memcmp(chunk_id, "anih", 4) != 0) {
            // TODO: Move file cursor instead of skipBytes
            err = mapReaderError(reader->discardAll(chunk_len));
            if (err != GetAniheaderFlagsError::Ok) return err;
            continue;
        }

        ANIHEADER aniheader;
        err = mapReaderError(reader->takeStruct(aniheader));
        if (err != GetAniheaderFlagsError::Ok) return err;
        out = aniheader.flags;
        return GetAniheaderFlagsError::Ok;
    }
}

} // namespace

bool isAnimatedIcon(utils::Reader *reader) {
    uint32_t flags;
    GetAniheaderFlagsError err = getAniheaderFlags(reader, flags);
    if (err != GetAniheaderFlagsError::Ok) return false;
    return (flags & AF_ICON) == AF_ICON;
}

} // namespace ani
} // namespace rc
