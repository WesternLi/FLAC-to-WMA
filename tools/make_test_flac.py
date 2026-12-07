#!/usr/bin/env python3
# 往 FLAC 注入一个 PICTURE 元数据块（用于测试封面写入）
import struct, sys, zlib

def make_png(width, height, rgb):
    """生成一个纯色 PNG"""
    def chunk(typ, data):
        c = struct.pack(">I", len(data)) + typ + data
        c += struct.pack(">I", zlib.crc32(typ + data) & 0xffffffff)
        return c
    raw = b""
    for y in range(height):
        raw += b"\x00" + bytes(rgb) * width
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    return png

def inject_picture(flac_path, out_path, png_bytes, mime="image/png", desc="Cover (front)", pic_type=3):
    with open(flac_path, "rb") as f:
        data = f.read()
    assert data[:4] == b"fLaC", "not a flac"
    pos = 4
    # 读取所有元数据块，标记最后一个
    blocks = []
    while True:
        header = data[pos:pos + 4]
        is_last = (header[0] & 0x80) != 0
        btype = header[0] & 0x7f
        length = int.from_bytes(header[1:4], "big")
        body = data[pos + 4:pos + 4 + length]
        blocks.append((btype, body, is_last))
        pos += 4 + length
        if is_last:
            break
    frames = data[pos:]

    # 构造 PICTURE 块
    mime_b = mime.encode()
    desc_b = desc.encode()
    pic = b""
    pic += struct.pack(">I", pic_type)          # picture type
    pic += struct.pack(">I", len(mime_b)) + mime_b
    pic += struct.pack(">I", len(desc_b)) + desc_b
    pic += struct.pack(">I", 32)                # width
    pic += struct.pack(">I", 32)                # height
    pic += struct.pack(">I", 24)                # depth
    pic += struct.pack(">I", 0)                 # colors
    pic += struct.pack(">I", len(png_bytes)) + png_bytes

    # 重排：原块(去掉last标记) + 新PICTURE(设为last)
    out = b"fLaC"
    new_blocks = []
    for btype, body, _ in blocks:
        new_blocks.append((btype, body))
    new_blocks.append((6, pic))  # 6 = PICTURE
    for i, (btype, body) in enumerate(new_blocks):
        is_last = (i == len(new_blocks) - 1)
        flag = 0x80 if is_last else 0x00
        out += bytes([flag | btype]) + len(body).to_bytes(3, "big") + body
    out += frames
    with open(out_path, "wb") as f:
        f.write(out)
    print(f"wrote {out_path}: {len(out)} bytes")

if __name__ == "__main__":
    src, dst = sys.argv[1], sys.argv[2]
    png = make_png(32, 32, (66, 133, 244))
    inject_picture(src, dst, png)
