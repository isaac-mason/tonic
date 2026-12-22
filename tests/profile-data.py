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
    start = RAW_HEADER + fields[2] + fields[3] * RAW_FUNCTION + fields[4]
    return "raw", fields[3], struct.unpack_from(f"<{fields[5]}Q", data, start)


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
