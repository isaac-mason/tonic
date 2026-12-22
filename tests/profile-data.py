import pathlib
import struct
import sys

RAW_MAGIC = b"\x81rforpl\xff"
RAW_VERSION = 11
RAW_HEADER = 19 * 8
RAW_FUNCTION = 72


def raw(data):
    fields = struct.unpack_from("<19Q", data)
    version = fields[1] & 0xFFFFFFFF
    if version != RAW_VERSION:
        sys.exit(f"profile-data: raw profile version {version} is not {RAW_VERSION}")
    functions = RAW_HEADER + fields[2]
    start = functions + fields[3] * RAW_FUNCTION + fields[4]
    counts = []
    for index in range(fields[3]):
        record = functions + index * RAW_FUNCTION
        pointer = struct.unpack_from("<Q", data, record + 16)[0]
        number = struct.unpack_from("<I", data, record + 56)[0]
        offset = (pointer - fields[13] + index * RAW_FUNCTION) % (1 << 64)
        counts += struct.unpack_from(f"<{number}Q", data, start + offset)
    return "raw", fields[3], counts


def gcda(data):
    functions = 0
    counts = []
    offset = 12
    while offset + 8 <= len(data):
        tag, words = struct.unpack_from("<2I", data, offset)
        offset += 8
        if tag == 0:
            break
        if tag == 0x01000000:
            functions += 1
        if tag == 0x01A10000:
            counts += struct.unpack_from(f"<{words // 2}Q", data, offset)
        offset += 4 * words
    return "gcda", functions, counts


contents = pathlib.Path(sys.argv[1]).read_bytes()
if contents[:8] == RAW_MAGIC:
    kind, functions, counts = raw(contents)
elif contents[:4] == b"adcg":
    kind, functions, counts = gcda(contents)
else:
    sys.exit(f"profile-data: {sys.argv[1]} is not a profile")
print(f"{kind} functions={functions} counts={','.join(map(str, sorted(counts)))}")
