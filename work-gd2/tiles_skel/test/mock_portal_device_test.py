#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Mock test HAI PHÍA cho GĐ5-D (Web Portal đẩy sách, quyết định 6.17).

Chạy server portal THẬT (../../portal/app.py, cổng test, dữ liệu tạm)
và một "device giả" bằng Python thực thi ĐÚNG giao thức phía máy mà
firmware (main/portal_client.c + main/devcode.c) sẽ dùng:

  1. Sinh MÃ MÁY từ MAC bằng thuật toán đã chốt (40 bit thấp của
     MAC -> 8 ký tự Crockford base32) — bản Python là transliteration
     độc lập; đồng thời biên dịch + chạy host_test_devcode.c (chính
     code C của firmware) để khẳng định C == Python == giá trị kỳ
     vọng ghi cứng.
  2. Phía web: đăng ký -> đăng nhập -> claim ĐÚNG mã máy đó ->
     portal cấp mã ghép đôi.
  3. Device giả: confirm sai mã -> 401; confirm đúng -> link_token
     64 hex (lưu lại như máy lưu NVS).
  4. Web đẩy 1 EPUB + 1 TXT -> device: GET status -> GET pending ->
     GET download (đối chiếu SHA-256 tự tính với header
     X-Book-Sha256 VÀ trường sha256 của pending, khớp mới "đổi tên"
     vào thư mục Books giả) -> POST ack sai SHA -> 409 -> ack đúng
     SHA -> delivered -> pending rỗng.
  5. Device POST /unlink -> token cũ gọi pending -> 401 (đúng hành
     vi máy tự xoá token local khi gặp 401).

Giới hạn đã ghi rõ trong báo cáo GĐ5-D: phía máy thật là C/ESP-IDF
(không chạy trên host được) — test này chứng minh GIAO THỨC hai phía
khớp nhau + thuật toán mã máy khớp giữa C và Python; phần C của
portal_client được kiểm bằng build firmware sạch.

Chạy: python3 test/mock_portal_device_test.py  (thoát 0 = PASS)
"""

import hashlib
import http.cookiejar
import io
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
PORTAL_DIR = os.path.abspath(os.path.join(PROJECT, "..", "..", "portal"))

CROCKFORD = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
RESULTS = []


def check(name, cond, extra=""):
    RESULTS.append((name, bool(cond)))
    print("[%s] %s %s" % ("PASS" if cond else "FAIL", name, extra))


# --- Thuật toán mã máy: transliteration Python của devcode.c --------
def device_code_from_mac(mac):
    v = 0
    for b in mac[1:6]:  # 40 bit thấp = mac[1..5]
        v = (v << 8) | b
    body = "".join(CROCKFORD[(v >> (35 - 5 * i)) & 0x1F] for i in range(8))
    return "MTL-%s-%s" % (body[:4], body[4:])


TEST_MAC = [0x02, 0x11, 0x22, 0x33, 0x44, 0x55]  # MAC GIẢ, locally-admin
TEST_CODE_EXPECT = "MTL-24H3-6H2N"


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def make_epub_bytes(title="Sách mẫu portal"):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip",
                   compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml",
                   '<?xml version="1.0"?><container version="1.0" '
                   'xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
                   '<rootfiles><rootfile full-path="content.opf" '
                   'media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr("content.opf",
                   '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" '
                   'unique-identifier="id" version="3.0"><metadata '
                   'xmlns:dc="http://purl.org/dc/elements/1.1/">'
                   '<dc:identifier id="id">urn:uuid:mock</dc:identifier>'
                   '<dc:title>%s</dc:title><dc:language>vi</dc:language></metadata>'
                   '<manifest><item id="c1" href="c1.xhtml" '
                   'media-type="application/xhtml+xml"/></manifest>'
                   '<spine><itemref idref="c1"/></spine></package>' % title)
        z.writestr("c1.xhtml",
                   '<html xmlns="http://www.w3.org/1999/xhtml"><body>'
                   '<p>Nội dung sách mẫu cho mock test portal.</p></body></html>')
    return buf.getvalue()


class WebClient:
    """Phía người dùng trên trình duyệt (có cookie phiên)."""

    def __init__(self, base):
        self.base = base
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))

    def req(self, method, path, data=None, headers=None, raw=False):
        r = urllib.request.Request(self.base + path, data=data, method=method,
                                   headers=headers or {})
        try:
            with self.opener.open(r, timeout=30) as resp:
                body = resp.read()
                return resp.status, (body if raw else body.decode("utf-8", "replace")), resp.headers
        except urllib.error.HTTPError as e:
            body = e.read()
            return e.code, (body if raw else body.decode("utf-8", "replace")), e.headers

    def form(self, path, fields):
        data = urllib.parse.urlencode(fields).encode()
        return self.req("POST", path, data=data,
                        headers={"Content-Type": "application/x-www-form-urlencoded"})

    def upload(self, path, filename, content, extra_fields=None):
        boundary = "----mock-device-" + secrets.token_hex(6)
        chunks = []
        for k, v in (extra_fields or {}).items():
            chunks.append(("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n"
                           % (boundary, k, v)).encode())
        chunks.append(("--%s\r\nContent-Disposition: form-data; name=\"file\"; "
                       "filename=\"%s\"\r\nContent-Type: application/octet-stream\r\n\r\n"
                       % (boundary, filename)).encode())
        chunks.append(content)
        chunks.append(("\r\n--%s--\r\n" % boundary).encode())
        return self.req("POST", path, data=b"".join(chunks),
                        headers={"Content-Type": "multipart/form-data; boundary=" + boundary})


class FakeDevice:
    """Device giả — bám đúng portal_client.c phía máy.

    - base_url + "/api/v1/..." (base mặc định production có /push;
      ở test này base là http://127.0.0.1:<port> không tiền tố).
    - Mọi request sau confirm đều gửi X-Device-Code + X-Link-Token.
    - Download: ghi .part, tự tính SHA-256, đối chiếu header
      X-Book-Sha256 và sha256 của pending; khớp mới đổi tên vào
      thư mục Books giả rồi ack bằng SHA tự tính.
    - Gặp 401: xoá token local (như portal_client khi bị thu hồi).
    """

    def __init__(self, base, mac, books_dir):
        self.base = base.rstrip("/")
        self.code = device_code_from_mac(mac)
        self.token = None
        self.account = None
        self.books_dir = books_dir
        self.opener = urllib.request.build_opener()
        # "Thẻ SD" giả cho quản lý từ xa: catalog = {đường dẫn tương
        # đối: bytes}; trash = thùng rác /.synctrash giả (xoá từ xa
        # của firmware là chuyển vào thùng rác, không xoá hẳn).
        self.catalog = {}
        self.trash = {}

    def _req(self, method, path, payload=None, auth=True, raw=False):
        headers = {"X-Device-Code": self.code}
        data = None
        if auth and self.token:
            headers["X-Link-Token"] = self.token
        if payload is not None:
            data = json.dumps(payload).encode()
            headers["Content-Type"] = "application/json"
        r = urllib.request.Request(self.base + path, data=data, method=method,
                                   headers=headers)
        try:
            with self.opener.open(r, timeout=30) as resp:
                body = resp.read()
                hdrs = resp.headers
                st = resp.status
        except urllib.error.HTTPError as e:
            body = e.read()
            hdrs = e.headers
            st = e.code
        if st == 401 and auth and self.token:
            # Như firmware: token bị thu hồi -> xoá local.
            self.token = None
            self.account = None
        if raw:
            return st, body, hdrs
        try:
            return st, json.loads(body.decode("utf-8")), hdrs
        except Exception:
            return st, {}, hdrs

    def confirm(self, pairing_code):
        st, resp, _ = self._req("POST", "/api/v1/link/confirm",
                                payload={"device_code": self.code,
                                         "pairing_code": pairing_code},
                                auth=False)
        if st == 200:
            self.token = resp.get("link_token")
            self.account = resp.get("account")
        return st, resp

    def status(self):
        return self._req("GET", "/api/v1/status")[:2]

    def pending(self):
        return self._req("GET", "/api/v1/pending")[:2]

    def pull_all(self):
        """Một phiên kéo sách như JOB_PULL của firmware.
        Trả (số sách mới, số lỗi, phase) — phase 'UNLINKED' khi 401."""
        st, _ = self.status()
        if st == 401:
            return 0, 0, "UNLINKED"
        if st != 200:
            return 0, 1, "ERROR"
        st, resp = self.pending()
        if st == 401:
            return 0, 0, "UNLINKED"
        if st != 200:
            return 0, 1, "ERROR"
        got = failed = 0
        for b in resp.get("books", []):
            st, data, hdrs = self._req(
                "GET", "/api/v1/books/%s/download" % b["id"], raw=True)
            if st == 401:
                return got, failed, "UNLINKED"
            if st != 200:
                failed += 1
                continue
            part = os.path.join(self.books_dir, ".portal.part")
            with open(part, "wb") as f:
                f.write(data)
            my_sha = hashlib.sha256(data).hexdigest()
            hdr_sha = hdrs.get("X-Book-Sha256") or ""
            if my_sha != b["sha256"] or (hdr_sha and my_sha != hdr_sha) \
                    or len(data) != b["size"]:
                os.remove(part)  # lệch -> xoá .part, không ack
                failed += 1
                continue
            os.replace(part, os.path.join(self.books_dir, b["filename"]))
            self.catalog["Books/" + b["filename"]] = data
            st, _, _ = self._req("POST", "/api/v1/books/%s/ack" % b["id"],
                                 payload={"sha256": my_sha})
            if st == 401:
                return got, failed, "UNLINKED"
            if st == 200:
                got += 1
            else:
                failed += 1
        return got, failed, "DONE"

    def unlink(self):
        return self._req("POST", "/api/v1/unlink")[:2]

    # --- Quản lý từ xa (bổ sung 6.17): bám portal_client.c bản mới ---
    def report_inventory(self):
        books = [{"name": n, "size": len(d)}
                 for n, d in sorted(self.catalog.items())]
        return self._req("POST", "/api/v1/inventory",
                         payload={"books": books})[:2]

    def commands(self):
        return self._req("GET", "/api/v1/commands")[:2]

    def ack_command(self, cid, ok, note=""):
        return self._req("POST", "/api/v1/commands/%d/ack" % cid,
                         payload={"ok": ok, "note": note})[:2]

    def upload_book(self, relpath):
        """POST /api/v1/upload: body thô + header X-Book-Filename."""
        data = self.catalog[relpath]
        headers = {"X-Device-Code": self.code,
                   "X-Book-Filename": urllib.parse.quote(relpath),
                   "Content-Type": "application/octet-stream"}
        if self.token:
            headers["X-Link-Token"] = self.token
        r = urllib.request.Request(self.base + "/api/v1/upload", data=data,
                                   method="POST", headers=headers)
        try:
            with self.opener.open(r, timeout=30) as resp:
                return resp.status, json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as e:
            e.read()
            if e.code == 401:
                self.token = None  # như firmware: bị thu hồi -> xoá local
            return e.code, {}

    def run_commands(self):
        """Một lượt thực thi lệnh từ xa như phần mới của JOB_PULL:
        lấy lệnh -> delete: chuyển 'thùng rác'; pull: upload -> ack.
        Trả (số xong, số lỗi, phase)."""
        st, resp = self.commands()
        if st == 401:
            return 0, 0, "UNLINKED"
        if st != 200:
            return 0, 1, "ERROR"
        done = failed = 0
        for cm in resp.get("commands", []):
            name, typ = cm["name"], cm["type"]
            if typ == "delete":
                if name in self.catalog:
                    self.trash[name] = self.catalog.pop(name)
                    st, _ = self.ack_command(cm["id"], True,
                                             "da chuyen vao thung rac")
                else:
                    st, _ = self.ack_command(cm["id"], True, "da khong con")
            elif typ == "pull":
                if name not in self.catalog:
                    st, _ = self.ack_command(cm["id"], False,
                                             "khong tim thay file")
                else:
                    ust, _ = self.upload_book(name)
                    if ust == 401:
                        return done, failed, "UNLINKED"
                    if ust == 200:
                        st, _ = self.ack_command(cm["id"], True,
                                                 "da tai len portal")
                    else:
                        st, _ = self.ack_command(
                            cm["id"], False, "portal tra HTTP %d" % ust)
            else:
                st, _ = self.ack_command(cm["id"], False,
                                         "lenh khong ho tro")
            if st == 401:
                return done, failed, "UNLINKED"
            if st == 200:
                done += 1
            else:
                failed += 1
        return done, failed, "DONE"


def wait_for(fn, timeout=30, interval=1):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            v = fn()
        except Exception:
            v = None
        if v:
            return v
        time.sleep(interval)
    return None


def build_c_devcode(tmp):
    """Biên dịch host_test_devcode.c (chính code C của firmware)."""
    out = os.path.join(tmp, "host_test_devcode")
    cmd = ["gcc", "-std=c11", "-Wall", "-Wextra", "-DDEVCODE_NO_ESP",
           "-I", os.path.join(PROJECT, "main"),
           os.path.join(HERE, "host_test_devcode.c"),
           os.path.join(PROJECT, "main", "devcode.c"), "-o", out]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout)
        print(r.stderr)
        return None
    return out


def main():
    tmp = tempfile.mkdtemp(prefix="portal-mock-")
    c_bin = build_c_devcode(tmp)
    check("biên dịch host_test_devcode.c (code C phía máy)", c_bin is not None)
    if not c_bin:
        return 1

    # 1) Thuật toán mã máy: C == Python == kỳ vọng ghi cứng
    mac_str = ":".join("%02X" % b for b in TEST_MAC)
    c_code = subprocess.run([c_bin, mac_str], capture_output=True,
                            text=True).stdout.strip()
    py_code = device_code_from_mac(TEST_MAC)
    check("mã máy C == Python", c_code == py_code, "C=%s Py=%s" % (c_code, py_code))
    check("mã máy == giá trị kỳ vọng", py_code == TEST_CODE_EXPECT, py_code)
    r = subprocess.run([c_bin], capture_output=True, text=True)
    check("host_test_devcode vector suite PASS", r.returncode == 0)
    code = py_code

    # 2) Dựng server portal thật
    port = free_port()
    base = "http://127.0.0.1:%d" % port
    data_dir = os.path.join(tmp, "portal-data")
    env = dict(os.environ)
    env.update({"PORTAL_HOST": "127.0.0.1", "PORTAL_PORT": str(port),
                "PORTAL_DATA_DIR": data_dir, "PORTAL_COOKIE_SECURE": "0"})
    proc = subprocess.Popen([sys.executable, os.path.join(PORTAL_DIR, "app.py")],
                            env=env, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    web = WebClient(base)
    books_dir = os.path.join(tmp, "Books")
    os.makedirs(books_dir)
    dev = FakeDevice(base, TEST_MAC, books_dir)
    try:
        ok = wait_for(lambda: web.req("GET", "/login")[0] == 200, timeout=30)
        check("server portal khởi động", ok)
        if not ok:
            return 1

        # 3) Web: đăng ký + claim đúng mã máy do thuật toán sinh
        st, body, _ = web.form("/register", {"email": "mock@example.com",
                                             "password": "matkhau-mock-123",
                                             "password2": "matkhau-mock-123"})
        check("đăng ký tài khoản", st in (200, 303) and "Máy của tôi" in body)
        st, body, _ = web.form("/devices/claim", {"code": code,
                                                  "name": "Máy mock GĐ5-D"})
        pm = re.search(r'<code class="big">([0-9A-Z]{8})</code>', body)
        check("claim mã máy (sinh bằng thuật toán) + có mã ghép đôi",
              pm is not None, "code=%s" % code)
        if not pm:
            return 1
        pairing = pm.group(1)
        m = re.search(r'action="[^"]*/devices/(\d+)/upload"', body)
        link_id = m.group(1) if m else None

        # 4) Device: confirm sai -> 401, đúng -> token
        st, _ = dev.confirm("00000000")
        check("confirm sai mã ghép đôi -> 401", st == 401, "st=%s" % st)
        st, resp = dev.confirm(pairing)
        check("confirm đúng mã -> link_token 64 hex",
              st == 200 and dev.token is not None and len(dev.token) == 64
              and dev.account == "mock@example.com", "st=%s" % st)
        st, resp = dev.status()
        check("GET status: linked=true, pending=0",
              st == 200 and resp.get("linked") is True and resp.get("pending") == 0)

        # 5) Web đẩy EPUB + TXT -> device kéo về, ack đúng quy trình
        epub = make_epub_bytes()
        txt = "Chương 1\n\nNội dung TXT mẫu cho mock test portal.\n".encode("utf-8")
        web.upload("/devices/%s/upload" % link_id, "sach-mock.epub", epub, {})
        web.upload("/devices/%s/upload" % link_id, "truyen-mock.txt", txt, {})
        st, resp = dev.pending()
        names = sorted(b["filename"] for b in resp.get("books", []))
        check("pending có đủ EPUB + TXT",
              st == 200 and names == ["sach-mock.epub", "truyen-mock.txt"],
              str(names))
        # ack sai SHA phải bị 409 trước khi kéo (dùng sách đầu tiên)
        b0 = resp["books"][0]
        st, _ = dev._req("POST", "/api/v1/books/%s/ack" % b0["id"],
                         payload={"sha256": "0" * 64})[:2]
        check("ack sai SHA -> 409", st == 409, "st=%s" % st)
        got, failed, phase = dev.pull_all()
        check("phiên kéo: 2 sách mới, 0 lỗi, DONE",
              (got, failed, phase) == (2, 0, "DONE"),
              "got=%d failed=%d phase=%s" % (got, failed, phase))
        with open(os.path.join(books_dir, "sach-mock.epub"), "rb") as f:
            check("EPUB trên 'máy' khớp byte bản đẩy", f.read() == epub)
        with open(os.path.join(books_dir, "truyen-mock.txt"), "rb") as f:
            check("TXT trên 'máy' khớp byte bản đẩy", f.read() == txt)
        st, resp = dev.pending()
        check("pending rỗng sau khi kéo + ack", resp.get("books") == [])
        st, resp = dev.status()
        check("status sau kéo: pending=0", resp.get("pending") == 0)

        # 5b) Quản lý từ xa: báo cáo danh mục -> web xếp lệnh -> máy
        # thực thi (xoá vào thùng rác + pull lên portal) -> ack
        st, resp = dev.report_inventory()
        check("device báo cáo danh mục: 2 sách",
              st == 200 and resp.get("count") == 2, "st=%s resp=%s" % (st, resp))
        st, body, _ = web.req("GET", "/devices/%s" % link_id)
        check("web hiện mục 'Sách đang có trên máy' + tên theo đường dẫn",
              "Sách đang có trên máy" in body and "Books/sach-mock.epub" in body)
        web.form("/devices/%s/command" % link_id,
                 {"type": "delete", "name": "Books/truyen-mock.txt"})
        web.form("/devices/%s/command" % link_id,
                 {"type": "pull", "name": "Books/sach-mock.epub"})
        st, resp = dev.commands()
        check("device thấy đúng 2 lệnh pending",
              st == 200 and len(resp.get("commands", [])) == 2, str(resp))
        done, failed, phase = dev.run_commands()
        check("device thực thi lệnh: 2 xong, 0 lỗi, DONE",
              (done, failed, phase) == (2, 0, "DONE"),
              "done=%d failed=%d phase=%s" % (done, failed, phase))
        check("sách bị xoá từ xa: vào thùng rác máy, rời catalog",
              "Books/truyen-mock.txt" not in dev.catalog
              and "Books/truyen-mock.txt" in dev.trash)
        st, body, _ = web.req("GET", "/devices/%s" % link_id)
        check("web hiện sách pull nguồn 'từ máy' + lệnh 'Đã xong'",
              "từ máy" in body and "Đã xong" in body)
        st, resp = dev.report_inventory()
        check("báo cáo lại sau lệnh: còn 1 sách", resp.get("count") == 1)

        # 5c) Cách ly hai máy: lệnh của máy 2 không lọt sang máy 1
        mac2 = [0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE]
        code2 = device_code_from_mac(mac2)
        st, body, _ = web.form("/devices/claim", {"code": code2,
                                                  "name": "Máy mock 2"})
        pm2 = re.search(r'<code class="big">([0-9A-Z]{8})</code>', body)
        m2 = re.search(r'action="[^"]*/devices/(\d+)/upload"', body)
        link2_id = m2.group(1) if m2 else None
        dev2 = FakeDevice(base, mac2, os.path.join(tmp, "Books2"))
        os.makedirs(dev2.books_dir, exist_ok=True)
        st, _ = dev2.confirm(pm2.group(1)) if pm2 else (0, {})
        check("máy 2 liên kết xong", st == 200 and dev2.token is not None)
        st, resp = dev2.commands()
        check("máy 2 chưa có lệnh nào", st == 200 and resp.get("commands") == [])
        dev2.catalog["Books/rieng.epub"] = epub
        dev2.report_inventory()
        web.form("/devices/%s/command" % link2_id,
                 {"type": "delete", "name": "Books/rieng.epub"})
        st, resp = dev2.commands()
        cmd2 = resp.get("commands", [])
        check("máy 2 thấy đúng lệnh của mình",
              len(cmd2) == 1 and cmd2[0]["type"] == "delete", str(cmd2))
        st, resp = dev.commands()
        check("máy 1 KHÔNG thấy lệnh của máy 2",
              all(c["id"] != cmd2[0]["id"] for c in resp.get("commands", [])))
        st, _ = dev.ack_command(cmd2[0]["id"], True, "ack hộ máy khác")
        check("máy 1 ack lệnh của máy 2 → 404", st == 404, "st=%s" % st)
        st, _ = dev2.ack_command(cmd2[0]["id"], True,
                                 "da chuyen vao thung rac")
        check("máy 2 ack lệnh của mình → 200", st == 200, "st=%s" % st)
        dev3 = FakeDevice(base, [0x02, 1, 2, 3, 4, 5], books_dir)
        st, _ = dev3.report_inventory()
        check("inventory khi chưa liên kết → 401", st == 401, "st=%s" % st)

        # 6) Unlink phía máy -> token cũ bị 401
        old_token = dev.token
        st, _ = dev.unlink()
        check("device unlink -> 200", st == 200, "st=%s" % st)
        dev.token = old_token  # thử dùng lại token cũ như máy chưa xoá
        st, _ = dev.pending()
        check("token cũ sau unlink -> 401", st == 401, "st=%s" % st)
        check("device giả đã tự xoá token local khi gặp 401",
              dev.token is None)

        failed_names = [n for n, okk in RESULTS if not okk]
        print("\n==== %d/%d PASS ====" % (len(RESULTS) - len(failed_names),
                                          len(RESULTS)))
        if failed_names:
            print("FAIL:", failed_names)
            return 1
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
