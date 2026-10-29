"""Unpacks FFXiMain.dll into the image the game runs (at its own base, 0x10000000), for the tests.

FFXiMain.dll's code (.text) is not in the file as it is: its raw size is 0, and the POL1 section holds it LZSS-packed
(a flag byte, most significant bit first: 1 a literal byte, 0 a two-byte reference, length (high 4 bits of the first
byte) + 3, distance back (low 4 bits of the first byte, then the second byte); distance 0 ends). The game's own stub
unpacks it at start-up. This lays out every section at its address, as Windows loads it, and puts the unpacked code
in .text: the result is byte for byte what the game has in memory at base 0x10000000.

usage: python tools/unpack.py <FFXiMain.dll> <image.bin>
       prints the build (the DLL's link time) and its SHA-256
"""
import datetime, hashlib, struct, sys


def sections(d):
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    if d[:2] != b'MZ' or d[pe:pe + 4] != b'PE\0\0':
        raise SystemExit('not a PE file')
    n, opt = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    stamp = struct.unpack_from('<I', d, pe + 8)[0]
    size_image, size_headers = struct.unpack_from('<II', d, pe + 24 + 56)
    out = {}
    for i in range(n):
        name, vsize, va, rsize, raw = struct.unpack_from('<8sIIII', d, pe + 24 + opt + 40 * i)
        out[name.rstrip(b'\0').decode('ascii', 'replace')] = (vsize, va, rsize, raw)
    return out, stamp, size_image, size_headers


def lzss(src, want):
    out, i, n = bytearray(), 0, len(src)
    while len(out) < want and i < n:
        flags = src[i]; i += 1
        for bit in range(8):
            if len(out) >= want:
                break
            if flags & (0x80 >> bit):
                out.append(src[i]); i += 1
                continue
            b0, b1 = src[i], src[i + 1]; i += 2
            dist, length = (b0 & 15) << 8 | b1, (b0 >> 4) + 3
            if dist == 0:
                return out
            if dist > len(out):
                raise SystemExit('the packed code is not in the format this knows (a reference before the start)')
            for _ in range(length):
                out.append(out[-dist])
    return out


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    d = open(sys.argv[1], 'rb').read()
    secs, stamp, size_image, size_headers = sections(d)
    if '.text' not in secs or 'POL1' not in secs:
        raise SystemExit('no .text and POL1 sections: not the FFXiMain.dll this knows')
    img = bytearray(size_image)
    img[:size_headers] = d[:size_headers]
    for vsize, va, rsize, raw in secs.values():
        n = min(rsize, vsize) if vsize else rsize
        img[va:va + n] = d[raw:raw + n]
    tvsize, tva, trsize, _ = secs['.text']
    if trsize != 0:
        raise SystemExit('.text is in the file already: not packed as this knows')
    pvsize, pva, prsize, praw = secs['POL1']
    code = lzss(d[praw:praw + prsize], tvsize)
    if len(code) != tvsize:
        raise SystemExit('unpacked %#x bytes of code, .text is %#x: not the format this knows' % (len(code), tvsize))
    img[tva:tva + tvsize] = code
    open(sys.argv[2], 'wb').write(img)
    when = datetime.datetime.fromtimestamp(stamp, datetime.timezone.utc).strftime('%Y-%m-%d %H:%M UTC')
    print('FFXiMain.dll linked %s, sha256 %s: unpacked to %s' % (when, hashlib.sha256(d).hexdigest()[:16], sys.argv[2]))


if __name__ == '__main__':
    main()
