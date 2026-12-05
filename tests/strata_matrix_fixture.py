"""Small real or generated row-major tiles; never imports a complete model."""
import os
from pathlib import Path
import random
import struct
from test_strata_sk import BLOCK


def matrices(count=4):
    model = os.environ.get('NEUROOS_MODEL_PACK')
    if not model:
        rng = random.Random(7831)
        return [dict(code=code, columns=2048, rows=count,
            weights=b''.join(struct.pack('<H4B', 0x3555, 0, 1, 127, 255) +
                              rng.randbytes(size - 6) for _ in range(8 * count)))
                for code, size in BLOCK.items()]
    result = {}
    with Path(model).open('rb') as image:
        header = image.read(4096)
        assert header[:8] == b'STRATA\0\1' and struct.unpack_from('<H', header, 14)[0] == 6
        sections = [struct.unpack_from('<QQ32sIIQ', header, 32 + i * 64) for i in range(6)]
        offset, length = sections[3][:2]
        assert 0 < length <= 1024 * 1024
        image.seek(offset)
        directory = image.read(length)
        assert len(directory) == length
        for i in range(length // 32):
            e = struct.unpack_from('<HBBHHQIIII', directory, i * 32)
            if not e[6]:
                continue
            for code, relative, columns in ((e[1], 1024, 2048), (e[2], e[7], 512)):
                if code in result:
                    continue
                assert code in BLOCK
                size = BLOCK[code] * (columns // 256) * count
                assert relative + size <= e[6] and e[5] + e[6] <= sections[4][1]
                absolute = sections[4][0] + e[5] + relative
                image.seek(absolute)
                raw = image.read(size)
                assert len(raw) == size
                result[code] = dict(code=code, columns=columns, rows=count, weights=raw,
                                    source_offset=absolute)
            if set(result) == set(BLOCK):
                break
    assert set(result) == set(BLOCK)
    return [result[code] for code in sorted(result)]


def vector(columns, seed=891):
    rng = random.Random(seed)
    return [rng.randrange(-8192, 8193) / 4096 for _ in range(columns)]


def dyadic(bits):
    sign = -1 if bits >> 31 else 1
    exponent = bits >> 23 & 255
    fraction = bits & 0x7fffff
    assert exponent != 255
    return (sign * (fraction | (0x800000 if exponent else 0)),
            exponent - 150 if exponent else -149)


def exact_fma_bits(a, b, c):
    """Integer dyadic arithmetic, then one nearest-even float32 rounding."""
    x, xe = dyadic(a)
    y, ye = dyadic(b)
    z, ze = dyadic(c)
    exponent = min(xe + ye, ze)
    total = ((x * y) << (xe + ye - exponent)) + (z << (ze - exponent))
    if not total:
        # Under RNE, only -0 plus -0 produces exact negative zero.
        return 0x80000000 if not x * y and not z and (a ^ b) >> 31 and c >> 31 else 0
    sign = 0x80000000 if total < 0 else 0
    total = abs(total)
    step = max(total.bit_length() - 1 + exponent - 23, -149)
    shift = step - exponent
    if shift > 0:
        rounded, remainder = divmod(total, 1 << shift)
        half = 1 << (shift - 1)
        rounded += remainder > half or (remainder == half and rounded & 1)
    else:
        rounded = total << -shift
    if not rounded:
        return sign
    power = rounded.bit_length() - 1 + step
    if power > 127:
        return sign | 0x7f800000
    if power < -126:
        return sign | rounded
    normalized = rounded >> max(rounded.bit_length() - 24, 0)
    return sign | ((power + 127) << 23) | (normalized & 0x7fffff)


def float_bits(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def bits_float(bits):
    return struct.unpack('<f', struct.pack('<I', bits))[0]


def dot_reference(code, raw, x):
    """Independent packed-integer planes + exact dyadic fma, same lane order."""
    lane = [0] * 32
    xb = [float_bits(v) for v in x]
    for b in range(len(x) // 256):
        data = raw[b * BLOCK[code]:(b + 1) * BLOCK[code]]
        scale = struct.unpack('<e', data[:2])[0]
        effective = [float_bits(scale * bits_float(float_bits(u / 255))) for u in data[2:6]]
        payload = data[6:]
        width = 2 if code == 3 else 4
        lowbytes = 64 if code == 3 else 128
        low, high = int.from_bytes(payload[:lowbytes], 'little'), int.from_bytes(payload[lowbytes:], 'little')
        for l in range(32):
            acc = 0
            for j in range(8):
                i = 8 * l + j
                if code == 8:
                    weight = struct.unpack('b', payload[i:i + 1])[0]
                else:
                    weight = (low >> (width * i)) & ((1 << width) - 1)
                    extra = code - width
                    if extra:
                        weight |= ((high >> (extra * i)) & ((1 << extra) - 1)) << width
                    weight -= ((1 << code) - 1) / 2
                acc = exact_fma_bits(float_bits(weight), xb[b * 256 + i], acc)
            lane[l] = exact_fma_bits(effective[l // 8], acc, lane[l])
    for offset in (16, 8, 4, 2, 1):
        for l in range(offset):
            lane[l] = float_bits(bits_float(lane[l]) + bits_float(lane[l + offset]))
    return lane[0]
