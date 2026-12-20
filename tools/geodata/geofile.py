"""Common header of the IC-705 geodata files (see README.md in the output
folder for the full description). Standard library only.

All integers are little-endian. Header (64 bytes):
  0  char[8] magic  b"IC7GEO\\0\\0"
  8  u16     format version (1)
  10 u8      kind  (1 quadtree, 2 municipality, 3 town, 4 SOTA, 5 POTA,
              6 SOTA zones, 7 POTA zones: build_sotapota.py)
  11 u8      quadtree depth (0 for other kinds)
  12 u32     record count
  16 u32     record size in bytes
  20 u32     offset of the records
  24 u32     aux count  (quadtree: nodes; town/points: string pool bytes)
  28 u32     aux offset
  32 u32     directory entry count
  36 u32     directory offset (12-byte entries: u32 key, u32 first, u32 count)
  40 char[8] build date, ASCII YYYYMMDD
  48 char[16] source tag, ASCII, NUL padded
"""
import struct

MAGIC = b"IC7GEO\0\0"
VERSION = 1
HEADER = struct.Struct("<8sHBBIIIIIII8s16s")
assert HEADER.size == 64

KIND_QUADTREE = 1
KIND_MUNI = 2
KIND_TOWN = 3
KIND_SOTA = 4
KIND_POTA = 5


def pack_header(kind, depth, nrec, recsize, recoff, naux, auxoff, ndir, diroff,
                date, tag):
    return HEADER.pack(MAGIC, VERSION, kind, depth, nrec, recsize, recoff,
                       naux, auxoff, ndir, diroff, date.encode("ascii"),
                       tag.encode("ascii"))


def unpack_header(buf):
    (magic, ver, kind, depth, nrec, recsize, recoff, naux, auxoff, ndir,
     diroff, date, tag) = HEADER.unpack(buf[:64])
    if magic != MAGIC:
        raise ValueError("bad magic")
    if ver != VERSION:
        raise ValueError("unsupported version %d" % ver)
    return dict(kind=kind, depth=depth, nrec=nrec, recsize=recsize,
                recoff=recoff, naux=naux, auxoff=auxoff, ndir=ndir,
                diroff=diroff, date=date.decode("ascii"),
                tag=tag.rstrip(b"\0").decode("ascii"))


def fixstr(s, n):
    """UTF-8, NUL padded to n bytes; never cuts a character."""
    b = s.encode("utf-8")
    if len(b) > n:
        raise ValueError("string too long for %d bytes: %r" % (n, s))
    return b + b"\0" * (n - len(b))


def getstr(b):
    return b.split(b"\0", 1)[0].decode("utf-8")
