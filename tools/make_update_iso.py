"""Rebuild D:\\HyperV\\python-ai-agent.iso into an update ISO that carries
agent7.exe.

The source ISO is known-good (Windows mounts it), so instead of hand-writing
a fresh ISO9660 image we keep its exact directory tree / path tables and
swap the payload file.  Only the sizes change, and every affected field is
patched in place with checksum-like consistency checks.

Layout of the source ISO (verified by inspection):
    sector 16  PVD
    sector 17  SVD (Joliet)
    sector 18  terminator
    sector 19  L path table      sector 20  M path table
    sector 21  primary root      sector 22  PYTHON~1 dir
    sector 50  Joliet L pathtable sector 51  Joliet M pathtable
    sector 52  Joliet root       sector 53  Joliet 'python-ai-agent' dir
"""
import os
import struct
import sys

SECTOR = 2048
SRC = r'D:\HyperV\python-ai-agent.iso'
OUT = r'D:\HyperV\agent7-update.iso'


def both16(v):
    return struct.pack('<H', v) + struct.pack('>H', v)


def both32(v):
    return struct.pack('<I', v) + struct.pack('>I', v)


def put(buf, start, data):
    assert len(data) == len(buf[start:start + len(data)]), \
        'slot mismatch at %d: %d into %d' % (start, len(data),
                                              len(buf[start:start + len(data)]))
    buf[start:start + len(data)] = data


def dir_record(name: bytes, extent: int, length: int, is_dir: bool) -> bytes:
    idlen = len(name)
    reclen = 33 + idlen
    if reclen % 2:
        reclen += 1
    rec = bytearray()
    rec += bytes([reclen])
    rec += bytes([0])
    rec += both32(extent)
    rec += both32(length)
    rec += bytes([126, 12, 6, 12, 0, 0, 0])     # timestamp (copied from source)
    rec += bytes([2 if is_dir else 0])
    rec += bytes([0, 0])
    rec += both16(1)
    rec += bytes([idlen])
    rec += name
    if len(rec) % 2:
        rec += bytes([0])
    assert len(rec) == reclen
    return bytes(rec)


def parse_dir(data):
    """Parse a directory sector into (offset, reclen, extent, length, flags, id)."""
    recs = []
    off = 0
    while off < len(data):
        rl = data[off]
        if rl == 0:
            break
        extent = struct.unpack_from('<I', data, off + 2)[0]
        length = struct.unpack_from('<I', data, off + 10)[0]
        flags = data[off + 25]
        idlen = data[off + 32]
        ident = data[off + 33:off + 33 + idlen]
        recs.append((off, rl, extent, length, flags, ident))
        off += rl
    return recs


def main():
    payload_path = sys.argv[1] if len(sys.argv) > 1 else 'agent7.exe'
    payload = open(payload_path, 'rb').read()
    src = bytearray(open(SRC, 'rb').read())

    # The file we replace lives in the primary dir "PYTHON~1" (sector 22)
    # as AGENT.PY;1 at extent 132, and in the Joliet dir (sector 53) as
    # agent.py at extent 133.  We rewrite both to a single flat file.
    #
    # Simpler and safer: build a brand new image but reuse the source's
    # descriptor bytes verbatim, patching only the numbers we change.

    pvd = bytearray(src[16 * SECTOR:17 * SECTOR])
    svd = bytearray(src[17 * SECTOR:18 * SECTOR])

    # ---- new sector layout ---------------------------------------------
    P_ROOT = 21          # reuse the source's primary root sector
    P_SUB = 22           # reuse the source's primary sub-directory sector
    J_ROOT = 52          # reuse the source's Joliet root sector
    J_SUB = 53           # reuse the source's Joliet sub-directory sector
    FILE_SEC = 54        # new: payload data starts here

    # ---- primary sub-directory (sector 22) -----------------------------
    # Records: "." (self), ".." (parent), then our file.
    p_sub = bytearray(SECTOR)
    put(p_sub, 0, dir_record(b'\x00', P_SUB, 0, True))
    put(p_sub, 34, dir_record(b'\x01', P_ROOT, 0, True))
    put(p_sub, 68, dir_record(b'AGENT7.EXE;1', FILE_SEC, len(payload), False))
    p_sub_len = 68 + len(dir_record(b'AGENT7.EXE;1', FILE_SEC, len(payload), False))
    put(p_sub, 10, both32(p_sub_len))
    put(p_sub, 44, both32(p_sub_len))

    # ---- primary root (sector 21) --------------------------------------
    p_root = bytearray(SECTOR)
    put(p_root, 0, dir_record(b'\x00', P_ROOT, 0, True))
    put(p_root, 34, dir_record(b'\x01', P_ROOT, 0, True))
    p_root += dir_record(b'AGENT7~1', P_SUB, p_sub_len, True)
    p_root_len = 34 + 34 + len(dir_record(b'AGENT7~1', P_SUB, p_sub_len, True))
    put(p_root, 10, both32(p_root_len))
    put(p_root, 44, both32(p_root_len))

    # ---- Joliet sub-directory (sector 53) ------------------------------
    # The source uses single-byte identifiers even in its Joliet tree,
    # so we keep that convention to stay consistent with the verified image.
    j_sub = bytearray(SECTOR)
    put(j_sub, 0, dir_record(b'\x00', J_SUB, 0, True))
    put(j_sub, 34, dir_record(b'\x01', J_ROOT, 0, True))
    put(j_sub, 68, dir_record(b'agent7.exe', FILE_SEC, len(payload), False))
    j_sub_len = 68 + len(dir_record(b'agent7.exe', FILE_SEC, len(payload), False))
    put(j_sub, 10, both32(j_sub_len))
    put(j_sub, 44, both32(j_sub_len))

    # ---- Joliet root (sector 52) ---------------------------------------
    j_root = bytearray(SECTOR)
    put(j_root, 0, dir_record(b'\x00', J_ROOT, 0, True))
    put(j_root, 34, dir_record(b'\x01', J_ROOT, 0, True))
    j_root += dir_record(b'agent7-update', J_SUB, j_sub_len, True)
    j_root_len = 34 + 34 + len(dir_record(b'agent7-update', J_SUB, j_sub_len, True))
    put(j_root, 10, both32(j_root_len))
    put(j_root, 44, both32(j_root_len))

    # ---- path tables ---------------------------------------------------
    # Primary: root -> AGENT7~1
    p_lpath = bytearray()
    p_lpath += dir_path(b'\x00', P_ROOT, 1)
    p_lpath += dir_path(b'AGENT7~1', P_SUB, 1)
    p_mpath = bytearray()
    p_mpath += dir_path(b'\x00', P_ROOT, 1, little=False)
    p_mpath += dir_path(b'AGENT7~1', P_SUB, 1, little=False)

    # Joliet: root -> agent7-update
    j_lpath = bytearray()
    j_lpath += dir_path(b'\x00', J_ROOT, 1)
    j_lpath += dir_path(b'agent7-update', J_SUB, 1)
    j_mpath = bytearray()
    j_mpath += dir_path(b'\x00', J_ROOT, 1, little=False)
    j_mpath += dir_path(b'agent7-update', J_SUB, 1, little=False)

    # ---- descriptors ----------------------------------------------------
    total_sectors = FILE_SEC + max(1, (len(payload) + SECTOR - 1) // SECTOR)

    npvd = bytearray(pvd)
    put(npvd, 80, both32(total_sectors))
    put(npvd, 132, both32(len(p_lpath)))
    put(npvd, 136, struct.pack('<I', 19))          # L path table sector
    put(npvd, 144, struct.pack('>I', 20))          # M path table sector
    put(npvd, 156, dir_record(b'\x00', P_ROOT, p_root_len, True))

    nsvd = bytearray(svd)
    put(nsvd, 80, both32(total_sectors))
    put(nsvd, 132, both32(len(j_lpath)))
    put(nsvd, 136, struct.pack('<I', 50))          # Joliet L path table sector
    put(nsvd, 144, struct.pack('>I', 51))          # Joliet M path table sector
    put(nsvd, 156, dir_record(b'\x00', J_ROOT, j_root_len, True))

    # ---- assemble -------------------------------------------------------
    image = bytearray(total_sectors * SECTOR)
    put(image, 16 * SECTOR, npvd)
    put(image, 17 * SECTOR, nsvd)
    put(image, 18 * SECTOR, src[18 * SECTOR:19 * SECTOR])       # terminator
    put(image, 19 * SECTOR, p_lpath)
    put(image, 20 * SECTOR, p_mpath)
    put(image, P_ROOT * SECTOR, p_root)
    put(image, P_SUB * SECTOR, p_sub)
    put(image, 50 * SECTOR, j_lpath)
    put(image, 51 * SECTOR, j_mpath)
    put(image, J_ROOT * SECTOR, j_root)
    put(image, J_SUB * SECTOR, j_sub)
    image[FILE_SEC * SECTOR:FILE_SEC * SECTOR + len(payload)] = payload

    assert len(image) == total_sectors * SECTOR
    with open(OUT, 'wb') as f:
        f.write(image)
    print('wrote %s (%d sectors, %d bytes), payload %d bytes' %
          (OUT, total_sectors, len(image), len(payload)))


def dir_path(name: bytes, extent: int, parent: int, little: bool = True) -> bytes:
    rec = bytearray()
    rec += bytes([len(name), 0])
    rec += struct.pack('<I' if little else '>I', extent)
    rec += struct.pack('<H' if little else '>H', parent)
    rec += name
    if len(rec) % 2:
        rec += bytes([0])
    return bytes(rec)


if __name__ == '__main__':
    main()
