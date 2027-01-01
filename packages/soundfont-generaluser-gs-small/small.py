import struct, sys
from array import array
from itertools import accumulate

RATE = 16000
LOUDNESS = 90
VELOCITY, INSTRUMENT, SAMPLE = 44, 41, 53


def chunks(data, off, end):
    while off < end:
        cid, size = struct.unpack_from("<4sI", data, off)
        yield cid, off + 8, size
        off += 8 + size + (size & 1)


def find(data, kind):
    for cid, off, size in chunks(data, 12, len(data)):
        if cid == b"LIST" and data[off:off + 4] == kind:
            return off + 4, off + size


def smooth(pcm, reach):
    n, sums = len(pcm), [0, *accumulate(pcm)]
    return array("h", ((sums[min(n, i + reach)] - sums[max(0, i - reach + 1)]) // (min(n, i + reach) - max(0, i - reach + 1)) for i in range(n)))


def shrink(pcm, ratio, first, loop_start):
    reach = 0.35 / ratio
    n, sums = len(pcm), [0, *accumulate(smooth(pcm, max(1, round(reach))))]
    out = array("h")
    for k in range(max(1, int(n * ratio))):
        x = loop_start + (k - first) / ratio
        a = max(0, min(n - 1, round(x - reach)))
        b = max(a + 1, min(n, round(x + reach) + 1))
        out.append((sums[b] - sums[a]) // (b - a))
    return out


def zones(pdta, prefix, first, last):
    bags, gens, mods = (pdta[prefix + k] for k in (b"bag", b"gen", b"mod"))
    for z in range(first, last):
        g0, m0, g1, m1 = struct.unpack_from("<4H", bags, z * 4)
        g = [struct.unpack_from("<HH", gens, i * 4) for i in range(g0, g1)]
        yield g, bytes(mods[m0 * 10:m1 * 10])


def one_layer(all_zones, target, keep):
    kept, common = [], None
    for g, m in all_zones:
        if not g or g[-1][0] != target:
            if common is None and not kept:
                common = dict(g)
                kept.append(([x for x in g if x[0] != VELOCITY], m))
            continue
        span = dict(g).get(VELOCITY, (common or {}).get(VELOCITY, 0x7F00))
        if span & 255 <= LOUDNESS <= span >> 8:
            kept.append(([x for x in g if x[0] != VELOCITY][:-1] + [(target, keep(g[-1][1]))], m))
    return kept


def pack(table, prefix, fmt, end):
    heads, bags, gens, mods, z = bytearray(), bytearray(), bytearray(), bytearray(), 0
    for fields, zs in table:
        heads += struct.pack(fmt, *fields[:-1], z) if prefix == b"i" else struct.pack(fmt, *fields[:3], z, 0, 0, 0)
        for g, m in zs:
            bags += struct.pack("<HH", len(gens) // 4, len(mods) // 10)
            gens += b"".join(struct.pack("<HH", *x) for x in g)
            mods += m
            z += 1
    heads += struct.pack(fmt, *end[:-1], z) if prefix == b"i" else struct.pack(fmt, *end, z, 0, 0, 0)
    bags += struct.pack("<HH", len(gens) // 4, len(mods) // 10)
    return heads, bags, gens + bytes(4), mods + bytes(10)


def reduce(pdta):
    insts, samples, table = {}, {}, []
    index = lambda d: lambda n: d.setdefault(n, len(d))
    phdr, inst = pdta[b"phdr"], pdta[b"inst"]
    for i in range(len(phdr) // 38 - 1):
        name, prog, bank, z = struct.unpack_from("<20sHHH", phdr, i * 38)
        after = struct.unpack_from("<H", phdr, i * 38 + 62)[0]
        if bank == 0 or (bank == 128 and prog == 0):
            table.append(((name, prog, bank), one_layer(zones(pdta, b"p", z, after), INSTRUMENT, index(insts))))
    itable = []
    for n in insts:
        name, z = struct.unpack_from("<20sH", inst, n * 22)
        after = struct.unpack_from("<H", inst, n * 22 + 42)[0]
        itable.append(((name, 0), one_layer(zones(pdta, b"i", z, after), SAMPLE, index(samples))))
    pdta[b"phdr"], pdta[b"pbag"], pdta[b"pgen"], pdta[b"pmod"] = pack(table, b"p", "<20sHHHIII", (b"EOP", 0, 0))
    pdta[b"inst"], pdta[b"ibag"], pdta[b"igen"], pdta[b"imod"] = pack(itable, b"i", "<20sH", (b"EOI", 0))
    old = pdta[b"shdr"]
    new = bytearray(b"".join(old[n * 46:n * 46 + 46] for n in samples))
    for i, n in enumerate(samples):
        link, = struct.unpack_from("<H", new, i * 46 + 42)
        if link in samples:
            struct.pack_into("<H", new, i * 46 + 42, samples[link])
        else:
            struct.pack_into("<HH", new, i * 46 + 42, 0, 1)
    pdta[b"shdr"] = new + old[-46:]


def main(src, dst):
    data = open(src, "rb").read()
    a, b = find(data, b"INFO")
    info = data[a:b]
    a, b = find(data, b"sdta")
    smpl = next(data[o:o + s] for c, o, s in chunks(data, a, b) if c == b"smpl")
    a, b = find(data, b"pdta")
    pdta = {c: bytearray(data[o:o + s]) for c, o, s in chunks(data, a, b)}
    reduce(pdta)
    shdr = pdta[b"shdr"]
    out, total = bytearray(), 0
    for i in range(len(shdr) // 46 - 1):
        name, start, end, ls, le, rate, key, corr, link, typ = struct.unpack_from("<20sIIIIIBbHH", shdr, i * 46)
        pcm = array("h", smpl[start * 2:end * 2])
        loop, ratio = le - ls, min(1, RATE / rate)
        if loop > 0 and ratio < 1:
            ratio = max(round(loop * ratio), 16 if loop >= 16 else loop) / loop
        if ratio < 1:
            first = round((ls - start) * ratio)
            pcm = shrink(pcm, ratio, first, ls - start)
            ls, le = first, first + round(loop * ratio)
            rate = round(rate * ratio)
        else:
            ls, le = ls - start, le - start
        at = len(out) // 2
        struct.pack_into("<20sIIIIIBbHH", shdr, i * 46, name, at, at + len(pcm), at + ls, at + le, rate, key, corr, link, typ)
        out += pcm.tobytes() + bytes(92)
    lst = lambda k, body: b"LIST" + struct.pack("<I", len(body) + 4) + k + body
    chunk = lambda c, d: c + struct.pack("<I", len(d)) + bytes(d) + (b"\0" if len(d) & 1 else b"")
    body = b"sfbk" + lst(b"INFO", info) + lst(b"sdta", chunk(b"smpl", out)) + lst(b"pdta", b"".join(chunk(c, d) for c, d in pdta.items()))
    open(dst, "wb").write(b"RIFF" + struct.pack("<I", len(body)) + body)


main(sys.argv[1], sys.argv[2])
