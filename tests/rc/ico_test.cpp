#include "test.h"

#include <string>
#include <string_view>

#include "rc/ico.h"

using rc::ico::IconDir;
using rc::ico::ImageType;
using rc::ico::ReadError;
using rc::utils::Reader;

namespace {

std::string iconData(const uint8_t *prefix, size_t prefix_len, bool zeros) {
    std::string data(reinterpret_cast<const char *>(prefix), prefix_len);
    if (zeros) data.append(16, '\0');
    return data;
}

} // namespace

TEST("icon") {
    const uint8_t prefix[] = {0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x10, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00};
    std::string data = iconData(prefix, sizeof(prefix), true);
    Reader fbs = Reader::fixed(data);
    IconDir icon;
    EXPECT_EQ(ReadError::Ok, rc::ico::read(&fbs, data.size(), icon));

    EXPECT_EQ(ImageType::icon, icon.image_type);
    EXPECT_EQ(static_cast<size_t>(1), icon.entries.size());
    icon.deinit();
}

TEST("icon too many images") {
    // Note that with verifying that all data sizes are within the file bounds and >= 16,
    // it's not possible to hit EOF when looking for more RESDIR structures, since they are
    // themselves 16 bytes long, so we'll always hit ImpossibleDataSize instead.
    const uint8_t prefix[] = {0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x10, 0x10, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00};
    std::string data = iconData(prefix, sizeof(prefix), true);
    Reader fbs = Reader::fixed(data);
    IconDir icon;
    EXPECT_EQ(ReadError::ImpossibleDataSize, rc::ico::read(&fbs, data.size(), icon));
}

TEST("icon data size past EOF") {
    const uint8_t prefix[] = {0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x10, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x10, 0x01, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00};
    std::string data = iconData(prefix, sizeof(prefix), true);
    Reader fbs = Reader::fixed(data);
    IconDir icon;
    EXPECT_EQ(ReadError::ImpossibleDataSize, rc::ico::read(&fbs, data.size(), icon));
}

TEST("icon data offset past EOF") {
    const uint8_t prefix[] = {0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x10, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x17, 0x00, 0x00, 0x00};
    std::string data = iconData(prefix, sizeof(prefix), true);
    Reader fbs = Reader::fixed(data);
    IconDir icon;
    EXPECT_EQ(ReadError::ImpossibleDataSize, rc::ico::read(&fbs, data.size(), icon));
}

TEST("icon data size too small") {
    const uint8_t prefix[] = {0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x10, 0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x0F, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00};
    std::string data = iconData(prefix, sizeof(prefix), false);
    Reader fbs = Reader::fixed(data);
    IconDir icon;
    EXPECT_EQ(ReadError::ImpossibleDataSize, rc::ico::read(&fbs, data.size(), icon));
}
