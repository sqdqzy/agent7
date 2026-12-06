"""List the root directory of an ISO9660 image (no mounting required)."""
import struct
import sys


def read_dir(f, extent, length):
    f.seek(extent * 2048)
    data = f.read(length)
    out = []
    i = 0
    while i < len(data):
        rec_len = data[i]
        if rec_len == 0:
            # advance to next 2048-byte sector
            i = ((i // 2048) + 1) * 2048
            continue
        name_len = data[i + 32]
        name = data[i + 33: i + 33 + name_len]
        try:
            nm = name.decode("utf-8")
        except UnicodeDecodeError:
            nm = name.decode("latin1")
        flags = data[i + 25]
        size = struct.unpack_from("<I", data, i + 10)[0]
        child = struct.unpack_from("<I", data, i + 2)[0]
        if nm not in (".\x00", "\x00", "\x01"):
            out.append((nm, size, "DIR" if flags & 2 else "FILE", child))
        i += rec_len
    return out


def main(path):
    f = open(path, "rb")
    f.seek(16 * 2048)
    pvd = f.read(2048)
    root = pvd[156:190]
    extent = struct.unpack_from("<I", root, 2)[0]
    length = struct.unpack_from("<I", root, 10)[0]
    print("=== %s ===" % path)
    print("root extent=%d len=%d" % (extent, length))
    for nm, size, kind, child in read_dir(f, extent, length):
        print("  [%s] %-50s %10d bytes" % (kind, nm.replace(";1", ""), size))
    f.close()


for p in sys.argv[1:]:
    try:
        main(p)
    except Exception as ex:
        print("ERROR %s: %r" % (p, ex))
