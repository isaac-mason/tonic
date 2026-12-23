import struct, sys
source, target, size = sys.argv[1], sys.argv[2], int(sys.argv[3])
data = bytearray(open(source, "rb").read())
offset, = struct.unpack_from("<Q", data, 32)
entry, count = struct.unpack_from("<HH", data, 54)
for i in range(count):
    at = offset + i * entry
    if struct.unpack_from("<I", data, at)[0] == 0x6474E551:
        print("stack size was", struct.unpack_from("<Q", data, at + 40)[0], "now", size)
        struct.pack_into("<Q", data, at + 40, size)
        break
else:
    sys.exit("no PT_GNU_STACK")
open(target, "wb").write(data)
