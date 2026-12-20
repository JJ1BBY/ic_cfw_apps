"""Minimal dBASE III (.dbf) reader (standard library only)."""
import struct


def read_dbf(path, encoding="cp932"):
    """Return (field_names, list_of_rows); each row is a list of str."""
    with open(path, "rb") as f:
        data = f.read()
    nrec, hlen, rlen = struct.unpack("<IHH", data[4:12])
    fields = []
    off = 32
    while data[off] != 0x0D:
        name = data[off:off + 11].split(b"\0")[0].decode("ascii")
        length = data[off + 16]
        fields.append((name, length))
        off += 32
    rows = []
    for i in range(nrec):
        rec = data[hlen + i * rlen:hlen + (i + 1) * rlen]
        p = 1  # skip deletion flag
        row = []
        for _, length in fields:
            row.append(rec[p:p + length].decode(encoding, "replace").strip())
            p += length
        rows.append(row)
    return [n for n, _ in fields], rows
