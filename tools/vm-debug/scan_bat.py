import struct, sys

FILES = {
    "BASE": r"D:\HyperV\Win7-Ult-x86\Win7-Ult-x86.vhdx",
    "CHILD": r"D:\HyperV\Win7-Ult-x86\Win7-Ult-x86_CC1821CF-C45C-4C00-8CC6-6411B0ACDD4D.avhdx",
}


def scan_regions(path, label):
    print("=== %s ===" % label)
    with open(path, 'rb') as f:
        data = f.read(16 * 1024 * 1024)
    for sig, name in ((b"BAT\x00", "BAT"), (b"bAT\x00", "bAT"), (b"meta", "meta"),
                      (b"head", "head")):
        i = data.find(sig)
        if i == -1:
            continue
        chunk_size = struct.unpack_from('<Q', data, i + 8)[0]
        chunk_ratio = struct.unpack_from('<I', data, i + 24)[0]
        entries = struct.unpack_from('<I', data, i + 28)[0]
        total = struct.unpack_from('<I', data, i + 32)[0]
        print("  %-5s @%d  chunkSize=%d (%d MB)  ratio=%d  entries=%d total=%d" %
              (name, i, chunk_size, chunk_size // 1048576, chunk_ratio, entries, total))
    # 文件头里的 chunk size（header 区）
    i = data.find(b"head")
    if i != -1:
        print("  head raw:", data[i:i + 40].hex(' '))


for label, path in FILES.items():
    scan_regions(path, label)
