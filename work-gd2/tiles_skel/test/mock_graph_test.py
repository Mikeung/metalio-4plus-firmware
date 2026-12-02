#!/usr/bin/env python3
"""Mock Microsoft Graph + device gia cho GĐ5-E (OneDrive mirror).

Server gia lap dung hop dong HTTP ma firmware (onedrive.c) dung:
  POST /consumers/oauth2/v2.0/devicecode -> user_code/device_code
  POST /consumers/oauth2/v2.0/token      -> poll 1: authorization_pending,
                                            poll 2: token; refresh_token
                                            grant -> access token moi
  GET  /v1.0/me                          -> {mail}
  GET  /v1.0/me/drive/root:/Metalio%20Books:/delta -> 2 sach + deltaLink
  GET  /v1.0/$delta?token=cursor1        -> 1 doi size + 1 deleted
  GET  /v1.0/$delta?token=hong           -> 410 Gone
  GET  /v1.0/me/drive/items/<id>/content -> 302 -> /download/<id>

Device gia (Python) bam dung trinh tu cua onedrive.c/mirror.c:
device code -> poll -> /me -> delta 1 (tai sach, doi size) ->
delta 2 (ap doi + xoa) -> cursor hong gap 410 -> resync.
Moi buoc assert; in PASS/FAIL tung muc + tong ket.
"""
import json
import sys
import threading
import urllib.request
import urllib.error
import urllib.parse
from http.server import BaseHTTPRequestHandler, HTTPServer

BOOK1 = b"EPUB-GIA-1 " * 100          # 1100 byte
BOOK2 = b"Sach trong thu muc con\n" * 40  # 920 byte
BOOK1_V2 = b"EPUB-GIA-1 BAN MOI " * 90   # kich thuoc khac ban 1

state = {"polls": 0, "refresh_used": False}

DELTA1 = {
    "value": [
        {"id": "FOLDER1", "name": "Metalio Books",
         "folder": {"childCount": 2},
         "parentReference": {"path": "/drive/root:"}},
        {"id": "ID-BOOK-1", "name": "Sach Mot.epub", "size": len(BOOK1),
         "file": {"mimeType": "application/epub+zip"},
         "parentReference": {"path": "/drive/root:/Metalio Books"}},
        {"id": "ID-BOOK-2", "name": "Sach Hai.txt", "size": len(BOOK2),
         "file": {"mimeType": "text/plain"},
         "parentReference": {
             "path": "/drive/root:/Metalio Books/Truyen Dai"}},
        {"id": "ID-ANCHOR", "name": ".metalio-sync-anchor", "size": 0,
         "file": {},
         "parentReference": {"path": "/drive/root:/Metalio Books"}},
        {"id": "ID-IMG", "name": "bia.jpg", "size": 10, "file": {},
         "parentReference": {"path": "/drive/root:/Metalio Books"}},
    ],
}
DELTA2 = {
    "value": [
        {"id": "ID-BOOK-1", "name": "Sach Mot.epub",
         "size": len(BOOK1_V2),
         "file": {"mimeType": "application/epub+zip"},
         "parentReference": {"path": "/drive/root:/Metalio Books"}},
        {"id": "ID-BOOK-2", "name": "Sach Hai.txt",
         "deleted": {"state": "deleted"},
         "parentReference": {
             "path": "/drive/root:/Metalio Books/Truyen Dai"}},
    ],
}


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        form = urllib.parse.parse_qs(self.rfile.read(n).decode())
        if self.path.endswith("/devicecode"):
            assert form.get("client_id"), "thieu client_id"
            assert "Files.ReadWrite" in form.get("scope", [""])[0]
            self._json(200, {
                "user_code": "TEST-CODE-9",
                "device_code": "DEVCODE-XYZ",
                "verification_url": "https://microsoft.com/link",
                "expires_in": 900, "interval": 1,
                "message": "mock"})
        elif self.path.endswith("/token"):
            grant = form.get("grant_type", [""])[0]
            if grant == "urn:ietf:params:oauth:grant-type:device_code":
                state["polls"] += 1
                if state["polls"] == 1:
                    self._json(400, {"error": "authorization_pending"})
                else:
                    self._json(200, {
                        "access_token": "ACCESS-1",
                        "refresh_token": "REFRESH-1", "expires_in": 3600})
            elif grant == "refresh_token":
                assert form.get("refresh_token") == ["REFRESH-1"]
                state["refresh_used"] = True
                self._json(200, {"access_token": "ACCESS-2",
                                 "expires_in": 3600})
            else:
                self._json(400, {"error": "unsupported_grant_type"})
        else:
            self._json(404, {"error": {"code": "itemNotFound"}})

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        auth = self.headers.get("Authorization", "")
        if u.path == "/download/ID-BOOK-1":
            body = BOOK1_V2 if state.get("v2") else BOOK1
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if u.path == "/download/ID-BOOK-2":
            self.send_response(200)
            self.send_header("Content-Length", str(len(BOOK2)))
            self.end_headers()
            self.wfile.write(BOOK2)
            return
        assert auth.startswith("Bearer ACCESS"), f"auth sai: {auth}"
        if u.path == "/v1.0/me":
            self._json(200, {"mail": "tester@example.com",
                             "userPrincipalName": "tester@example.com"})
        elif u.path == "/v1.0/me/drive/root:/Metalio%20Books:/delta":
            d = dict(DELTA1)
            d["@odata.deltaLink"] = (
                f"http://127.0.0.1:{PORT}/v1.0/$delta?token=cursor1")
            self._json(200, d)
        elif u.path == "/v1.0/$delta":
            tok = urllib.parse.parse_qs(u.query).get("token", [""])[0]
            if tok == "cursor1":
                state["v2"] = True
                d = dict(DELTA2)
                d["@odata.deltaLink"] = (
                    f"http://127.0.0.1:{PORT}/v1.0/$delta?token=cursor2")
                self._json(200, d)
            elif tok == "cursor2":
                self._json(200, {"value": [],
                                 "@odata.deltaLink":
                                 f"http://127.0.0.1:{PORT}/v1.0/$delta"
                                 "?token=cursor2"})
            else:
                self._json(410, {"error": {"code": "resyncRequired"}})
        elif u.path.startswith("/v1.0/me/drive/items/") and \
                u.path.endswith("/content"):
            item = u.path.split("/")[5]
            self.send_response(302)
            self.send_header("Location", f"/download/{item}")
            self.end_headers()
        else:
            self._json(404, {"error": {"code": "itemNotFound"}})


def req(method, url, data=None, token=None):
    r = urllib.request.Request(url, method=method)
    body = None
    if data is not None:
        body = urllib.parse.urlencode(data).encode()
        r.add_header("Content-Type",
                     "application/x-www-form-urlencoded")
    if token:
        r.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(r, data=body, timeout=10) as resp:
            return resp.status, resp.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


results = []


def check(name, cond):
    results.append((name, bool(cond)))
    print(("PASS " if cond else "FAIL ") + name)


def main():
    global PORT
    srv = HTTPServer(("127.0.0.1", 0), H)
    PORT = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{PORT}"
    auth = f"{base}/consumers/oauth2/v2.0"

    # 1) Device code flow nhu onedrive.c
    st, body = req("POST", f"{auth}/devicecode",
                   {"client_id": "00000000-test-client-id",
                    "scope": "Files.ReadWrite offline_access"})
    dc = json.loads(body)
    check("devicecode tra user_code + verification_url",
          st == 200 and dc["user_code"] == "TEST-CODE-9" and
          dc["verification_url"] == "https://microsoft.com/link")

    st, body = req("POST", f"{auth}/token",
                   {"grant_type":
                    "urn:ietf:params:oauth:grant-type:device_code",
                    "client_id": "00000000-test-client-id",
                    "device_code": dc["device_code"]})
    check("poll 1: 400 authorization_pending",
          st == 400 and
          json.loads(body)["error"] == "authorization_pending")
    st, body = req("POST", f"{auth}/token",
                   {"grant_type":
                    "urn:ietf:params:oauth:grant-type:device_code",
                    "client_id": "00000000-test-client-id",
                    "device_code": dc["device_code"]})
    tok = json.loads(body)
    check("poll 2: nhan access + refresh token",
          st == 200 and tok["access_token"] == "ACCESS-1" and
          tok["refresh_token"] == "REFRESH-1")
    access = tok["access_token"]

    # 2) Refresh grant
    st, body = req("POST", f"{auth}/token",
                   {"grant_type": "refresh_token",
                    "client_id": "00000000-test-client-id",
                    "refresh_token": "REFRESH-1",
                    "scope": "Files.ReadWrite offline_access"})
    check("refresh_token grant -> access moi",
          st == 200 and
          json.loads(body)["access_token"] == "ACCESS-2")
    access = "ACCESS-2"

    # 3) /me
    st, body = req("GET", f"{base}/v1.0/me", token=access)
    check("/me tra email tai khoan",
          st == 200 and
          json.loads(body)["mail"] == "tester@example.com")

    # 4) Delta lan 1 (khong cursor): loc dung sach + anchor
    st, body = req(
        "GET", f"{base}/v1.0/me/drive/root:/Metalio%20Books:/delta",
        token=access)
    d1 = json.loads(body)
    books = [i for i in d1["value"]
             if "folder" not in i and
             i["name"].rsplit(".", 1)[-1].lower() in ("epub", "txt")]
    names = sorted(i["name"] for i in books)
    check("delta1: dung 2 sach (bo folder/jpg/anchor)",
          names == ["Sach Hai.txt", "Sach Mot.epub"])
    cursor = d1["@odata.deltaLink"]
    check("delta1: co deltaLink lam cursor", "cursor1" in cursor)

    # 5) Tai sach qua /content theo redirect + doi chieu size
    for item in books:
        st, data = req(
            "GET", f"{base}/v1.0/me/drive/items/{item['id']}/content",
            token=access)
        check(f"tai {item['name']}: size khop ({item['size']})",
              st == 200 and len(data) == item["size"])

    # 6) Delta lan 2 bang cursor: 1 doi + 1 xoa
    st, body = req("GET", cursor, token=access)
    d2 = json.loads(body)
    changed = [i for i in d2["value"] if "deleted" not in i]
    deleted = [i for i in d2["value"] if "deleted" in i]
    check("delta2: 1 item doi size",
          len(changed) == 1 and
          changed[0]["size"] == len(BOOK1_V2))
    check("delta2: 1 item facet deleted",
          len(deleted) == 1 and deleted[0]["id"] == "ID-BOOK-2")
    st, data = req(
        "GET", f"{base}/v1.0/me/drive/items/ID-BOOK-1/content",
        token=access)
    check("tai lai ban moi: dung noi dung + size v2",
          data == BOOK1_V2)

    # 7) Cursor hong -> 410 -> resync
    bad = cursor.replace("cursor1", "hong")
    st, body = req("GET", bad, token=access)
    check("cursor hong: HTTP 410 (resync)", st == 410)
    st, body = req(
        "GET", f"{base}/v1.0/me/drive/root:/Metalio%20Books:/delta",
        token=access)
    check("resync: delta lai tu dau thanh cong", st == 200)

    srv.shutdown()
    n_ok = sum(1 for _, ok in results if ok)
    print(f"\nmock graph test: {n_ok}/{len(results)} dat")
    return 0 if n_ok == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
