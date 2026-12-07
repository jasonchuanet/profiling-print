import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def write_tiff(path, *, bits=8, endian="<", profile=False, tiled=False,
               planar=False, ppi=(300, 300), orientation=1, alpha=False):
    """Write a small TIFF with independently generated, distinct channel samples."""
    width, height, channels = 17, 9, 4 if alpha else 3
    values = [(i * 257 + i // 3) % (1 << bits) for i in range(width * height * channels)]
    sample_type = "B" if bits == 8 else "H"

    def pixels(plane, x, y, block_width, block_height):
        samples = [plane] if planar else range(channels)
        block = [
            values[(row * width + column) * channels + sample]
            if row < height and column < width else 0
            for row in range(y, y + block_height)
            for column in range(x, x + block_width)
            for sample in samples
        ]
        return struct.pack(endian + sample_type * len(block), *block)

    if tiled:
        blocks = [zlib.compress(pixels(plane, x, 0, 16, 16))
                  for plane in range(channels if planar else 1) for x in (0, 16)]
    else:
        blocks = [pixels(plane, 0, 0, width, height)
                  for plane in range(channels if planar else 1)]

    def shorts(*values):
        return 3, len(values), struct.pack(endian + "H" * len(values), *values)

    def longs(*values):
        return 4, len(values), struct.pack(endian + "I" * len(values), *values)

    offset_tag, length_tag = (324, 325) if tiled else (273, 279)
    tags = {
        256: longs(width), 257: longs(height), 258: shorts(*([bits] * channels)),
        259: shorts(8 if tiled else 1), 262: shorts(2), 274: shorts(orientation),
        277: shorts(channels), 284: shorts(2 if planar else 1),
        offset_tag: longs(*([0] * len(blocks))), length_tag: longs(*map(len, blocks)),
    }
    if tiled:
        tags.update({322: longs(16), 323: longs(16)})
    else:
        tags[278] = longs(height)
    if ppi:
        tags[282] = (5, 1, struct.pack(endian + "II", ppi[0], 1))
        tags[283] = (5, 1, struct.pack(endian + "II", ppi[1], 1))
        tags[296] = shorts(2)
    if alpha:
        tags[338] = shorts(2)
    if profile:
        marker = b"TEST ICC PROFILE BYTES"
        tags[34675] = (7, len(marker), marker)

    table_size = 8 + 2 + 12 * len(tags) + 4
    position = table_size + sum(len(value) for _, _, value in tags.values() if len(value) > 4)
    offsets = []
    for block in blocks:
        offsets.append(position)
        position += len(block)
    tags[offset_tag] = longs(*offsets)

    file = bytearray(b"II" if endian == "<" else b"MM")
    file.extend(struct.pack(endian + "HIH", 42, 8, len(tags)))
    extras = bytearray()
    for tag, (type_code, count, value) in sorted(tags.items()):
        file.extend(struct.pack(endian + "HHI", tag, type_code, count))
        if len(value) > 4:
            file.extend(struct.pack(endian + "I", table_size + len(extras)))
            extras.extend(value)
        else:
            file.extend(value.ljust(4, b"\0"))
    file.extend(bytes(4))
    path.write_bytes(file + extras + b"".join(blocks))
    return struct.pack(">" + sample_type * len(values), *values)


def run(*args, ok=True):
    process = subprocess.run([sys.argv[1], *args], capture_output=True)
    assert (process.returncode == 0) == ok, process.stderr.decode()
    return process


def check_pdf(path, expected, bits):
    pdf = path.read_bytes()
    assert b"/DeviceRGB" in pdf and b"/Interpolate false" in pdf
    assert b"/OutputIntent" not in pdf and b"/ICCBased" not in pdf
    assert b"TEST ICC PROFILE BYTES" not in pdf
    assert f"/BitsPerComponent {bits}".encode() in pdf
    image = re.search(rb"5 0 obj\n.*?/Length 6 0 R >>\nstream\n", pdf, re.S)
    length = int(re.search(rb"\n6 0 obj\n(\d+)\nendobj", pdf).group(1))
    assert zlib.decompress(pdf[image.end():image.end() + length]) == expected
    xref = int(re.search(rb"startxref\n(\d+)\n%%EOF", pdf).group(1))
    assert pdf[xref:].startswith(b"xref\n0 7\n")
    for number, offset in enumerate(pdf[xref:].splitlines()[3:9], 1):
        assert pdf[int(offset[:10]):].startswith(f"{number} 0 obj\n".encode())
    return pdf


with tempfile.TemporaryDirectory() as temp:
    directory = Path(temp)
    source = directory / "target with spaces.tiff"
    for case, options in enumerate([
        {"profile": True},
        {"bits": 16, "endian": "<"},
        {"bits": 16, "endian": ">", "tiled": True, "planar": True, "orientation": 6},
        {"tiled": True},
        {"planar": True},
    ]):
        expected = write_tiff(source, **options)
        output = directory / f"target{case}.pdf"
        run("pdf", "--landscape", source, output)
        pdf = check_pdf(output, expected, options.get("bits", 8))
        assert b"0 1 -1 0 612.000000 0 cm" in pdf
        if options.get("orientation") == 6:
            assert b"0.000000 -4.080000 2.160000 0.000000" in pdf
        else:
            assert b"4.080000 0.000000 0.000000 2.160000 393.960000 304.920000" in pdf

    output = directory / "check.pdf"
    write_tiff(source, ppi=None)
    assert b"resolution" in run("pdf", source, output, ok=False).stderr.lower()
    assert not output.exists()
    run("pdf", "--ppi", "300", source, output)
    saved = output.read_bytes()
    run("pdf", "--ppi", "400", source, output, ok=False)
    assert output.read_bytes() == saved
    output.unlink()
    assert b"printable area" in run("pdf", "--ppi", "1", source, output, ok=False).stderr
    assert not output.exists()

    write_tiff(source, alpha=True)
    assert b"alpha" in run("inspect", source, ok=False).stderr
    write_tiff(source)
    source.write_bytes(source.read_bytes()[:-10])
    run("pdf", source, output, ok=False)
    assert not output.exists()

print("TIFF samples, PDF color space, placement, and invalid inputs passed.")
