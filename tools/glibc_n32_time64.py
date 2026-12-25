import sys
from pathlib import Path

if len(sys.argv) != 2:
    sys.exit("usage: glibc_n32_time64.py <abilists>")
path = Path(sys.argv[1])
data = path.read_bytes()
position = 0


def byte():
    global position
    position += 1
    return data[position - 1]


def text():
    global position
    end = data.index(0, position)
    result = data[position:end].decode()
    position = end + 1
    return result


def number():
    result = shift = 0
    while True:
        value = byte()
        result |= (value & 127) << shift
        shift += 7
        if value < 128:
            return result


def encode(value):
    result = bytearray()
    while value > 127:
        result.append(value & 127 | 128)
        value >>= 7
    result.append(value)
    return bytes(result)


libraries = [text() for _ in range(byte())]
versions = [(byte(), byte(), byte()) for _ in range(byte())]
targets = [text() for _ in range(byte())]
o32 = 1 << targets.index("mips-linux-gnu")
n32 = sum(1 << index for index, target in enumerate(targets) if "gnun32" in target)
output = bytearray(data[:position])
added = 0
for objects in (False, True):
    start = position
    count = byte() | byte() << 8
    output += data[start:position]
    more = False
    for _ in range(count):
        start = position
        if not more:
            name = text()
        output += data[start:position]
        included = number()
        start = position
        if objects:
            number()
        library = byte()
        more = library < 128
        listed = []
        while True:
            version = byte()
            listed.append(versions[version & 127])
            if version > 127:
                break
        if not objects and libraries[library & 127] == "c" and "64" in name and included & o32 and not included & n32 and min(listed) >= (2, 34, 0):
            included |= n32
            added += 1
        output += encode(included) + data[start:position]
path.write_bytes(output + data[position:])
print(f"added {added} symbols")
