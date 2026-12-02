#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Sinh EPUB mau tieng Viet cho host test GĐ3-B1 + trich fixtures.

- sample.epub: 2 chuong, NCX, bia PNG (properties="cover-image").
- sample_jpg.epub: giong het nhung bia JPEG (de kiem chung tren may
  that o vong sau — host test khong giai ma JPEG).
- fixtures/: cac member da trich san de host_test.c chay duong phan
  tich (container -> opf -> ncx -> xhtml -> text, png cover).
"""
import os
import zipfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
FIX = os.path.join(HERE, "fixtures")
os.makedirs(FIX, exist_ok=True)

MIMETYPE = "application/epub+zip"

CONTAINER = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
"""

OPF = """<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" unique-identifier="BookID" version="2.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf">
    <dc:title>Truyện Mẫu Tiếng Việt</dc:title>
    <dc:creator opf:role="aut">Tác Giả Mẫu</dc:creator>
    <dc:language>vi</dc:language>
    <dc:identifier id="BookID">urn:uuid:gd3b1-sample</dc:identifier>
    <meta name="cover" content="cover-img"/>
  </metadata>
  <manifest>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="chap1" href="chap1.xhtml" media-type="application/xhtml+xml"/>
    <item id="chap2" href="chap2.xhtml" media-type="application/xhtml+xml"/>
    <item id="cover-img" href="Images/cover.png" media-type="image/png" properties="cover-image"/>
    <item id="style" href="style.css" media-type="text/css"/>
  </manifest>
  <spine toc="ncx">
    <itemref idref="chap1"/>
    <itemref idref="chap2"/>
  </spine>
</package>
"""

NCX = """<?xml version="1.0" encoding="UTF-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="urn:uuid:gd3b1-sample"/></head>
  <docTitle><text>Truyện Mẫu Tiếng Việt</text></docTitle>
  <navMap>
    <navPoint id="np1" playOrder="1">
      <navLabel><text>Chương Một: Mở Đầu</text></navLabel>
      <content src="chap1.xhtml"/>
    </navPoint>
    <navPoint id="np2" playOrder="2">
      <navLabel><text>Chương Hai: Kết Thúc</text></navLabel>
      <content src="chap2.xhtml"/>
    </navPoint>
  </navMap>
</ncx>
"""

CHAP1 = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Chương Một</title></head>
<body>
<h1>Chương Một: Mở Đầu</h1>
<p>Đây là chương một của truyện mẫu. Nhân vật chính tên là &#272;ạt, sống ở Hà Nội &amp; làm nghề sửa đồng hồ.</p>
<p>Một buổi sáng, anh ta nhận được một lá thư lạ: &quot;Hãy đến ga Hàng Cỏ lúc 5 giờ.&quot;</p>
</body></html>
"""

CHAP2 = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Chương Hai</title></head>
<body>
<h1>Chương Hai: Kết Thúc</h1>
<p>Chương hai ngắn hơn. Mọi chuyện kết thúc êm đẹp &lt;hết&gt;.</p>
<div>Dòng trong div cũng phải thành một đoạn riêng.</div>
</body></html>
"""

CSS = "body { margin: 5%; } p { text-align: justify; }"


def make_cover_png(path):
    w, h = 200, 300
    img = Image.new("L", (w, h))
    px = img.load()
    for y in range(h):
        for x in range(w):
            # Gradient cheo + dam o goc de kiem gia tri pixel.
            v = (x * 255 // w + y * 255 // h) // 2
            if x < 20 and y < 20:
                v = 0
            if x >= w - 20 and y >= h - 20:
                v = 255
            px[x, y] = v
    img.save(path, format="PNG")


def make_cover_jpg(path):
    img = Image.open(path.replace(".jpg", ".png")).convert("RGB")
    img.save(path, format="JPEG", quality=85)


def build_epub(out_path, cover_name, cover_bytes):
    with zipfile.ZipFile(out_path, "w") as z:
        # mimetype: member dau tien, stored (theo chuan OCF).
        z.writestr(zipfile.ZipInfo("mimetype"), MIMETYPE,
                   compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", CONTAINER,
                   compress_type=zipfile.ZIP_DEFLATED)
        opf = OPF.replace("Images/cover.png", "Images/" + cover_name)
        if cover_name.endswith(".jpg"):
            opf = opf.replace('media-type="image/png"',
                              'media-type="image/jpeg"')
        z.writestr("OEBPS/content.opf", opf,
                   compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/toc.ncx", NCX, compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/chap1.xhtml", CHAP1,
                   compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/chap2.xhtml", CHAP2,
                   compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/style.css", CSS,
                   compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/Images/" + cover_name, cover_bytes,
                   compress_type=zipfile.ZIP_DEFLATED)


def main():
    png_path = os.path.join(FIX, "cover.png")
    make_cover_png(png_path)
    with open(png_path, "rb") as f:
        png_bytes = f.read()
    jpg_path = os.path.join(FIX, "cover.jpg")
    make_cover_jpg(jpg_path)
    with open(jpg_path, "rb") as f:
        jpg_bytes = f.read()

    build_epub(os.path.join(HERE, "sample.epub"), "cover.png", png_bytes)
    build_epub(os.path.join(HERE, "sample_jpg.epub"), "cover.jpg",
               jpg_bytes)

    # Trich fixtures cho host_test.c.
    members = {
        "container.xml": CONTAINER,
        "content.opf": OPF,
        "toc.ncx": NCX,
        "chap1.xhtml": CHAP1,
        "chap2.xhtml": CHAP2,
    }
    for name, data in members.items():
        with open(os.path.join(FIX, name), "w", encoding="utf-8") as f:
            f.write(data)
    print("da sinh sample.epub, sample_jpg.epub va fixtures/")


if __name__ == "__main__":
    main()
