"""Danh sách bộ icon theo kiểu giao diện (Mike 03/12: mỗi giao diện đi kèm
một bộ icon đặc trưng). Chỉ bộ giấy phép mở (MIT/ISC/Apache-2.0), giữ
LICENSE gốc trong tools/icons/<thư mục>/ và ghi công ở
THIRD_PARTY_NOTICES.

File cục bộ: tools/icons/<thư mục>/<ô>.svg (thường) và <ô>-on.svg (đặc,
nếu bộ có). fetch_packs.py tải về từ jsDelivr theo URL dưới đây.

Mỗi mục: tên -> (thư mục, ghi công, {ô: (svg thường, svg đặc|None)}),
URL_OFF/URL_ON: mẫu URL theo tên gốc trong bộ.
"""

J = "https://cdn.jsdelivr.net/npm/"

# tên -> dict(dir, credit, license, off, on, names{ô: tên gốc})
SPEC = {
    "phosphor": dict(
        credit="Phosphor Icons 2.1.1 (MIT, (c) 2023 Phosphor Icons)",
        license=J + "@phosphor-icons/core@2.1.1/LICENSE",
        off=J + "@phosphor-icons/core@2.1.1/assets/bold/{n}-bold.svg",
        on=J + "@phosphor-icons/core@2.1.1/assets/fill/{n}-fill.svg",
        names=dict(home="house", transfer="arrows-left-right",
                   device="device-tablet", settings="sliders",
                   library="books", wifi="wifi-high", light="sun",
                   bookmark="bookmark-simple", toc="list-bullets",
                   book="book-open", battery="battery-full",
                   clock="clock")),
    "lucide": dict(
        credit="Lucide 1.86.0 (ISC, (c) Lucide Contributors)",
        license=J + "lucide-static@1.86.0/LICENSE",
        off=J + "lucide-static@1.86.0/icons/{n}.svg", on=None,
        names=dict(home="house", transfer="arrow-left-right",
                   device="tablet", settings="settings", library="library",
                   wifi="wifi", light="sun", bookmark="bookmark",
                   toc="table-of-contents", book="book-open",
                   battery="battery-full", clock="clock")),
    "matround": dict(
        credit="Material Symbols Rounded 0.49.0 (Apache-2.0, Google)",
        license=J + "@material-symbols/svg-400@0.49.0/LICENSE",
        off=J + "@material-symbols/svg-400@0.49.0/rounded/{n}.svg",
        on=J + "@material-symbols/svg-400@0.49.0/rounded/{n}-fill.svg",
        names=dict(home="home", transfer="swap_horiz",
                   device="tablet_android", settings="settings",
                   library="local_library", wifi="wifi", light="light_mode",
                   bookmark="bookmark", toc="toc", book="menu_book",
                   battery="battery_full", clock="schedule")),
    "matsharp": dict(
        credit="Material Symbols Sharp 0.49.0 (Apache-2.0, Google)",
        license=J + "@material-symbols/svg-400@0.49.0/LICENSE",
        off=J + "@material-symbols/svg-400@0.49.0/sharp/{n}-fill.svg",
        on=None,
        names=dict(home="home", transfer="swap_horiz",
                   device="tablet_android", settings="settings",
                   library="local_library", wifi="wifi", light="light_mode",
                   bookmark="bookmark", toc="toc", book="menu_book",
                   battery="battery_full", clock="schedule")),
    "pixel": dict(
        credit="pixelarticons 2.4.2 (MIT, (c) Gerrit Halfmann)",
        # lưới 24: dựng 144 px để thu về 72 (3x) / 48 (2x) đều nguyên lần
        px=144,
        license=J + "pixelarticons@2.4.2/LICENSE",
        off=J + "pixelarticons@2.4.2/svg/{n}.svg", on=None,
        names=dict(home="home", transfer="arrows-horizontal",
                   device="tablet", settings="sliders", library="library",
                   wifi="wifi", light="sun", bookmark="bookmark",
                   toc="bulletlist", book="book-open",
                   battery="battery-full", clock="clock")),
    # Remix bỏ: từ 01/2026 đổi sang "Remix Icon License v1.0" (cấm phát
    # lại thành bộ icon) — không còn là Apache-2.0.
    "iconoir": dict(
        credit="Iconoir 7.12.2 (MIT, (c) Luca Burgio)",
        license=J + "iconoir@7.12.2/LICENSE",
        off=J + "iconoir@7.12.2/icons/regular/{n}.svg",
        on=J + "iconoir@7.12.2/icons/solid/{n}.svg",
        names=dict(home="home-simple", transfer="data-transfer-both",
                   device="smartphone-device", settings="settings",
                   library="book-stack", wifi="wifi", light="sun-light",
                   bookmark="bookmark-book", toc="list", book="open-book",
                   battery="battery-full", clock="clock")),
    "bootstrap": dict(
        credit="Bootstrap Icons 1.13.2 (MIT, (c) The Bootstrap Authors)",
        license=J + "bootstrap-icons@1.13.2/LICENSE",
        off=J + "bootstrap-icons@1.13.2/icons/{n}.svg",
        on=J + "bootstrap-icons@1.13.2/icons/{n}-fill.svg",
        names=dict(home="house", transfer="arrow-left-right",
                   device="tablet", settings="gear", library="bookshelf",
                   wifi="wifi", light="brightness-high", bookmark="bookmark",
                   toc="list-ul", book="book", battery="battery-full",
                   clock="clock")),
    "carbon": dict(
        credit="Carbon Icons 11.93.0 (Apache-2.0, (c) IBM)",
        license=J + "@carbon/icons@11.93.0/LICENSE",
        off=J + "@carbon/icons@11.93.0/svg/32/{n}.svg", on=None,
        names=dict(home="home", transfer="arrows--horizontal",
                   device="tablet", settings="settings--adjust",
                   library="catalog", wifi="wifi", light="light",
                   bookmark="bookmark", toc="list--bulleted", book="book",
                   battery="battery--full", clock="time")),
    "tabler": dict(
        credit="Tabler Icons 3.55.0 (MIT, (c) Paweł Kuna)",
        license=J + "@tabler/icons@3.55.0/LICENSE",
        off=J + "@tabler/icons@3.55.0/icons/outline/{n}.svg",
        on=J + "@tabler/icons@3.55.0/icons/filled/{n}.svg",
        names=dict(home="home", transfer="transfer",
                   device="device-tablet", settings="adjustments",
                   library="books", wifi="wifi", light="sun",
                   bookmark="bookmark", toc="list-details", book="book",
                   battery="battery-4", clock="clock")),
    # 03/12: kiểu Đồng hồ (mặt đồng hồ kiểu Pebble) — nét đặc, tròn.
    "hero": dict(
        credit="Heroicons 2.2.0 (MIT, (c) Tailwind Labs, Inc.)",
        license=J + "heroicons@2.2.0/LICENSE",
        off=J + "heroicons@2.2.0/24/outline/{n}.svg",
        on=J + "heroicons@2.2.0/24/solid/{n}.svg",
        names=dict(home="home", transfer="arrows-right-left",
                   device="device-tablet", settings="adjustments-horizontal",
                   library="building-library", wifi="wifi", light="sun",
                   bookmark="bookmark", toc="list-bullet", book="book-open",
                   battery="battery-100", clock="clock")),
}

import os as _os

_HERE = _os.path.dirname(_os.path.abspath(__file__))


def _local(name):
    d = _os.path.join(_HERE, name)
    out = {}
    for slot in SPEC[name]["names"]:
        off = slot + ".svg"
        on = slot + "-on.svg"
        if not _os.path.exists(_os.path.join(d, off)):
            continue
        out[slot] = (off, on if _os.path.exists(_os.path.join(d, on))
                     else None)
    return out


# Thứ tự bộ = chỉ số ICON_PACK_* trong C. Thêm bộ mới thì nối vào CUỐI.
PACKS = {n: (n, SPEC[n]["credit"], _local(n)) for n in SPEC}
PACK_PX = {n: SPEC[n].get("px", 96) for n in SPEC}
