# gen_sync_html.py — sinh main/sync_html.h tu main/sync_section.html
# (trang web nhung vao webfile.c). Chay: python3 test/gen_sync_html.py
import os
base = os.path.join(os.path.dirname(__file__), "..", "main")
raw = open(os.path.join(base, "sync_section.html"), encoding="utf-8").read()
out = []
for ch in raw:
    if ch == '"': out.append('\\"')
    elif ch == '\\': out.append('\\\\')
    elif ch == '\n': out.append('\\n')
    elif ch == '\t': out.append('\\t')
    elif ord(ch) < 0x20: out.append('\\x%02x' % ord(ch))
    else: out.append(ch)
s = ''.join(out)
lines = ['// sync_html.h — TU DONG SINH tu main/sync_section.html,',
         '// KHONG sua tay. Sinh lai bang test/gen_sync_html.py.',
         '#pragma once', '', 'static const char SYNC_SECTION_HTML[] =']
parts = s.split('\\n')
for p in parts[:-1]:
    lines.append('    "%s\\n"' % p)
if parts[-1]:
    lines.append('    "%s"' % parts[-1])
lines[-1] += ';'
lines.append('')
open(os.path.join(base, "sync_html.h"), "w").write('\n'.join(lines))
print("da sinh sync_html.h")
