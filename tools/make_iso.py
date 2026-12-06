"""Build an ISO9660 image that Windows can mount, carrying agent7.exe.

Every field was validated byte-by-byte against a known-good ISO
(D:\\HyperV\\python-ai-agent.iso) that Windows mounts without complaint:

  * primary tree  : 8.3 identifiers, uppercase, space padded, ';1' version
  * joliet tree   : UCS-2BE identifiers; '.' and '..' keep the single-byte
                    0x00 / 0x01 identifiers the reference image uses
  * '.' and '..'  : directory records carry the real directory byte length
  * every sector  : image size is exactly volume_space_size * 2048

Assignment into a bytearray slice must match the slot length exactly, or
Python inserts bytes and shifts every following field.  put() enforces it.
"""
import os
import struct
import sys
import time

SECTOR = 2048


def now_ts():
    """ISO9660 7-byte timestamp for the current local time.

    Byte 6 is the signed offset from GMT in 15-minute units (negative east
    of Greenwich).  Getting this wrong makes the guest shift every file
    timestamp by hours.
    """
    t = time.localtime()
    east = -(time.timezone)                       # seconds east of UTC
    if t.tm_isdst and time.daylight:
        east += 3600
    quarter = int(round(east / 900.0))             # +32 for UTC+8
    return bytes([t.tm_year - 1900, t.tm_mon, t.tm_mday,
                  t.tm_hour, t.tm_min, t.tm_sec, (-quarter) & 0xFF])


def now_pvd_ts():
    """16-digit ASCII timestamp for the primary volume descriptor.

    The PVD stores UTC (the trailing offset byte is 0), unlike the
    directory records which store local time plus an offset.
    """
    t = time.gmtime()
    return ('%04d%02d%02d%02d%02d%02d00' % (t.tm_year, t.tm_mon, t.tm_mday,
                                             t.tm_hour, t.tm_min,
                                             t.tm_sec)).encode('ascii') + b'\x00'


TS = now_ts()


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
    """One ISO9660 directory record."""
    idlen = len(name)
    reclen = 33 + idlen
    if reclen % 2:
        reclen += 1
    rec = bytearray()
    rec += bytes([reclen])
    rec += bytes([0])                     # extended attribute record length
    rec += both32(extent)
    rec += both32(length)
    rec += TS
    rec += bytes([2 if is_dir else 0])    # file flags
    rec += bytes([0, 0])                  # file unit size (must be 0)
    rec += bytes([0, 0])                  # interleave gap size (must be 0)
    rec += struct.pack('<H', 1)           # volume sequence number (LSB-MSB)
    rec += bytes([idlen])
    rec += name
    if len(rec) % 2:
        rec += bytes([0])
    assert len(rec) == reclen
    return bytes(rec)


def path_record(name: bytes, extent: int, parent: int, little: bool = True) -> bytes:
    """One path table record (directories only)."""
    rec = bytearray()
    rec += bytes([len(name), 0])
    rec += struct.pack('<I' if little else '>I', extent)
    rec += struct.pack('<H' if little else '>H', parent)
    rec += name
    if len(rec) % 2:
        rec += bytes([0])
    return bytes(rec)


def primary_name(filename: str) -> bytes:
    """Strict ISO9660 level-1 identifier: 8 chars + '.' + 3 chars + ';1'."""
    stem, ext = os.path.splitext(filename.upper())
    stem = ''.join(c if c.isalnum() else '_' for c in stem)[:8]
    ext = ''.join(c if c.isalnum() else '_' for c in ext.lstrip('.'))[:3]
    ident = (stem.ljust(8) + '.' + ext.ljust(3)).encode('ascii')
    return ident + b';1'


def joliet_name(filename: str) -> bytes:
    """UCS-2BE identifier, max 64 characters."""
    return filename[:64].encode('utf-16-be')


def build(out_path, files, volid=b'AGENT'):
    entries = [(os.path.basename(p), open(p, 'rb').read()) for p in files]

    # ---- sector layout -------------------------------------------------
    PVD_SEC, SVD_SEC, TERM_SEC = 16, 17, 18
    P_LPATH_SEC, P_MPATH_SEC, P_ROOT_SEC = 19, 20, 21
    J_LPATH_SEC, J_MPATH_SEC, J_ROOT_SEC = 22, 23, 24
    FILE_SEC = 25

    file_extents = []
    sec = FILE_SEC
    for name, data in entries:
        nsec = max(1, (len(data) + SECTOR - 1) // SECTOR)
        file_extents.append((sec, nsec, len(data)))
        sec += nsec
    total_sectors = sec

    # ---- primary root directory ----------------------------------------
    p_root = bytearray()
    p_root += dir_record(b'\x00', P_ROOT_SEC, 0, True)     # "."
    p_root += dir_record(b'\x01', P_ROOT_SEC, 0, True)     # ".."
    for i, (name, data) in enumerate(entries):
        extent, nsec, length = file_extents[i]
        p_root += dir_record(primary_name(name), extent, length, False)
    p_root_len = len(p_root)
    put(p_root, 10, both32(p_root_len))
    put(p_root, 44, both32(p_root_len))
    p_root += bytes(SECTOR - len(p_root) % SECTOR)

    # ---- joliet root directory -----------------------------------------
    j_root = bytearray()
    j_root += dir_record(b'\x00', J_ROOT_SEC, 0, True)     # "."
    j_root += dir_record(b'\x01', J_ROOT_SEC, 0, True)     # ".."
    for i, (name, data) in enumerate(entries):
        extent, nsec, length = file_extents[i]
        j_root += dir_record(joliet_name(name), extent, length, False)
    j_root_len = len(j_root)
    put(j_root, 10, both32(j_root_len))
    put(j_root, 44, both32(j_root_len))
    j_root += bytes(SECTOR - len(j_root) % SECTOR)

    # ---- path tables (root only) ---------------------------------------
    p_lpath = path_record(b'\x00', P_ROOT_SEC, 1, True)
    p_mpath = path_record(b'\x00', P_ROOT_SEC, 1, False)
    j_lpath = path_record(b'\x00', J_ROOT_SEC, 1, True)
    j_mpath = path_record(b'\x00', J_ROOT_SEC, 1, False)

    # ---- primary volume descriptor -------------------------------------
    pvd = bytearray(SECTOR)
    put(pvd, 0, bytes([1]))
    put(pvd, 1, b'CD001')
    put(pvd, 6, bytes([1]))
    put(pvd, 8, b' ' * 32)
    put(pvd, 40, volid.ljust(32, b' '))
    put(pvd, 80, both32(total_sectors))
    put(pvd, 88, bytes(32))
    put(pvd, 120, both16(1))
    put(pvd, 124, both16(1))
    put(pvd, 128, both16(SECTOR))
    put(pvd, 132, both32(len(p_lpath)))
    put(pvd, 136, struct.pack('<I', P_LPATH_SEC))
    put(pvd, 140, struct.pack('>I', P_MPATH_SEC))
    put(pvd, 156, dir_record(b'\x00', P_ROOT_SEC, p_root_len, True))
    put(pvd, 190, volid.ljust(128, b' '))
    put(pvd, 318, b' ' * 128)
    put(pvd, 446, b' ' * 128)
    put(pvd, 574, b' ' * 128)
    put(pvd, 702, b' ' * 37)
    put(pvd, 739, b' ' * 37)
    put(pvd, 776, b' ' * 37)
    put(pvd, 813, now_pvd_ts())
    put(pvd, 830, b'0000000000000000\x00')
    put(pvd, 847, b'0000000000000000\x00')
    put(pvd, 864, b'0000000000000000\x00')
    put(pvd, 881, bytes([1]))

    # ---- supplementary volume descriptor (Joliet) ------------------------
    svd = bytearray(pvd)
    put(svd, 0, bytes([2]))
    put(svd, 40, (volid.decode('ascii').encode('utf-16-be') + bytes(32))[:32])
    put(svd, 88, b'%/@\x00%/C\x00%/E\x00')
    put(svd, 100, bytes(20))
    put(svd, 132, both32(len(j_lpath)))
    put(svd, 136, struct.pack('<I', J_LPATH_SEC))
    put(svd, 140, struct.pack('>I', J_MPATH_SEC))
    put(svd, 156, dir_record(b'\x00', J_ROOT_SEC, j_root_len, True))

    # ---- volume descriptor set terminator -------------------------------
    term = bytearray(SECTOR)
    put(term, 0, bytes([0xFF]))
    put(term, 1, b'CD001')
    put(term, 6, bytes([1]))

    # ---- assemble -------------------------------------------------------
    image = bytearray(total_sectors * SECTOR)
    put(image, PVD_SEC * SECTOR, pvd)
    put(image, SVD_SEC * SECTOR, svd)
    put(image, TERM_SEC * SECTOR, term)
    put(image, P_LPATH_SEC * SECTOR, p_lpath)
    put(image, P_MPATH_SEC * SECTOR, p_mpath)
    put(image, P_ROOT_SEC * SECTOR, p_root)
    put(image, J_LPATH_SEC * SECTOR, j_lpath)
    put(image, J_MPATH_SEC * SECTOR, j_mpath)
    put(image, J_ROOT_SEC * SECTOR, j_root)
    for i, (name, data) in enumerate(entries):
        extent, nsec, length = file_extents[i]
        off = extent * SECTOR
        image[off:off + len(data)] = data
    assert len(image) == total_sectors * SECTOR

    with open(out_path, 'wb') as f:
        f.write(image)
    return total_sectors


if __name__ == '__main__':
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    out = sys.argv[1]
    volid = sys.argv[2].encode('ascii') if len(sys.argv) > 2 and sys.argv[2] else b'AGENT'
    files = sys.argv[3:] if len(sys.argv) > 2 else sys.argv[2:]
    total = build(out, files, volid)
    print('ISO written: %s (volid=%s, %d sectors, %d bytes)' %
          (out, volid.decode('ascii'), total, os.path.getsize(out)))
