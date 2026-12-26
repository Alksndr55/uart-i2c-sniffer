#!/usr/bin/env python3
"""Render approval mockups: annotated board map and proposed dashboard layout."""

from __future__ import annotations

from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "mockups"
FONTS = Path(r"C:\Windows\Fonts")

BG = "#eef2f7"
CARD = "#ffffff"
INK = "#152238"
MUTED = "#667085"
LINE = "#d7dee8"
NAVY = "#0f2138"
NAVY_2 = "#193552"
BLUE = "#0b77d9"
GREEN = "#0e9373"
PURPLE = "#8847bf"
AMBER = "#d88a08"
SLATE = "#4b5d73"
SOFT_BLUE = "#e8f3fc"
SOFT_GREEN = "#e5f5ef"
SOFT_PURPLE = "#f2eafb"
SOFT_AMBER = "#fff4dc"


def font(name: str, size: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(str(FONTS / name), size)


def text(draw: ImageDraw.ImageDraw, xy, value, *, f, fill=INK, anchor="la"):
    draw.text(xy, value, font=f, fill=fill, anchor=anchor)


def rounded(draw, box, radius, fill, outline=None, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def pill(draw, box, label, *, f, bg, fg, outline=None):
    rounded(draw, box, (box[3] - box[1]) // 2, bg, outline, 1)
    text(draw, ((box[0] + box[2]) / 2, (box[1] + box[3]) / 2), label, f=f, fill=fg, anchor="mm")


def make_board_map() -> Image.Image:
    w, h = 1500, 940
    im = Image.new("RGB", (w, h), CARD)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((1, 1, w - 2, h - 2), radius=22, outline=LINE, width=2)

    f_h1 = font("segoeuib.ttf", 34)
    f_sub = font("segoeui.ttf", 16)
    f_pin = font("consolab.ttf", 14)
    f_pill = font("segoeuib.ttf", 13)
    f_card_title = font("segoeuib.ttf", 17)
    f_mono = font("consola.ttf", 15)
    f_monob = font("consolab.ttf", 15)
    f_small = font("segoeui.ttf", 13)
    f_tiny = font("segoeui.ttf", 12)

    text(d, (50, 28), "Карта платы · ESP32 DevKitC‑32, 30 контактов", f=f_h1)
    text(d, (52, 75), "Вид сверху · антенна слева, USB‑C справа · цветом отмечены только выводы, занятые мостом", f=f_sub, fill=MUTED)

    # Board dimensions and pin geometry.
    bx0, by0, bx1, by1 = 45, 230, 1000, 660
    pin_x = [100 + i * (820 / 14) for i in range(15)]  # 100..920
    top_y, bottom_y = 252, 638
    # Real DOIT ESP32 DevKit V1 (30-pin) order, top view with antenna at left
    # and USB at right: top row is the original right header top-to-bottom,
    # bottom row is the original left header top-to-bottom.
    top_pins = ["D23", "D22", "TX0", "RX0", "D21", "D19", "D18", "D5", "D17", "D16", "D4", "D2", "D15", "GND", "3V3"]
    bottom_pins = ["EN", "VP", "VN", "D34", "D35", "D32", "D33", "D25", "D26", "D27", "D14", "D12", "D13", "GND", "VIN"]

    # PCB body.
    rounded(d, (bx0, by0, bx1, by1), 28, "#17212c", "#2d3c4d", 3)
    # Antenna keep-out and copper meander.
    rounded(d, (bx0 + 8, by0 + 10, 184, by1 - 10), 20, "#0d141c")
    for i, xx in enumerate(range(70, 171, 18)):
        d.line((xx, 314, xx, 564), fill="#8b6a25", width=5)
        if i < 5:
            d.line((xx, 314, xx + 18, 314), fill="#8b6a25", width=5)
            d.line((xx, 564, xx + 18, 564), fill="#8b6a25", width=5)
    text(d, (116, 594), "антенна", f=f_tiny, fill="#b9a16b", anchor="mm")

    # ESP-WROOM-32 shield.
    rounded(d, (176, 302, 586, 590), 12, "#c5ccd4", "#929daa", 2)
    rounded(d, (187, 313, 575, 579), 8, "#d3d9df", "#aab4bf", 1)
    text(d, (381, 365), "ESP-WROOM-32", f=font("segoeuib.ttf", 28), fill="#3d4957", anchor="mm")
    text(d, (381, 400), "Wi‑Fi 2,4 ГГц · Bluetooth не используется", f=font("segoeui.ttf", 14), fill="#5e6b79", anchor="mm")
    # Decorative shield details.
    for yy in (434, 446, 458):
        d.line((260, yy, 455, yy), fill="#b2bbc5", width=3)
    for ix, iy in ((498, 424), (518, 424), (498, 444), (518, 444), (498, 464), (518, 464)):
        rounded(d, (ix, iy, ix + 13, iy + 13), 2, "#aab4bf")
    d.ellipse((506, 535, 520, 549), fill="#707c89")
    text(d, (228, 535), "30‑pin DevKitC", f=font("segoeuib.ttf", 14), fill="#687583")

    # Regulator, passives, CH340C.
    rounded(d, (620, 330, 694, 389), 5, "#242a31", "#58636f", 1)
    text(d, (657, 360), "AMS1117", f=font("segoeui.ttf", 11), fill="#d7dee8", anchor="mm")
    rounded(d, (724, 332, 760, 374), 5, "#e5b64a", "#a67a18", 1)
    rounded(d, (775, 333, 805, 368), 4, "#272d34", "#59646f", 1)

    chip_box = (718, 407, 832, 492)
    rounded(d, chip_box, 5, "#20262d", "#66727e", 2)
    for xx in range(730, 825, 15):
        rounded(d, (xx, 397, xx + 7, 407), 1, "#d6b56a")
        rounded(d, (xx, 492, xx + 7, 502), 1, "#d6b56a")
    for yy in range(420, 486, 13):
        rounded(d, (707, yy, 718, yy + 6), 1, "#d6b56a")
        rounded(d, (832, yy, 843, yy + 6), 1, "#d6b56a")
    text(d, (775, 451), "CH340C", f=font("segoeuib.ttf", 15), fill="#f2f5f8", anchor="mm")
    text(d, (775, 523), "USB ↔ UART0", f=f_tiny, fill="#aebdcc", anchor="mm")

    # Buttons, USB-C, D2 LED. With antenna left/USB right, BOOT is the upper
    # button near USB and EN is the lower one (mirrors the portrait DOIT board).
    rounded(d, (862, 310, 918, 354), 7, "#cfd5dc", "#808c99", 2)
    rounded(d, (871, 319, 909, 345), 5, "#343c47", "#1a2028", 2)
    text(d, (890, 369), "BOOT", f=f_tiny, fill="#d1dae4", anchor="mm")
    rounded(d, (862, 553, 918, 597), 7, "#cfd5dc", "#808c99", 2)
    rounded(d, (871, 562, 909, 588), 5, "#343c47", "#1a2028", 2)
    text(d, (890, 612), "EN", f=f_tiny, fill="#d1dae4", anchor="mm")
    rounded(d, (983, 389, 1054, 511), 17, "#bcc3ca", "#737f8c", 2)
    rounded(d, (994, 402, 1051, 498), 11, "#2a323c", "#626f7d", 1)
    text(d, (1025, 524), "USB‑C", f=font("segoeuib.ttf", 13), fill=INK, anchor="mm")
    # D2 LED near top edge.
    d.ellipse((668, 283, 698, 313), fill="#f9d46f", outline="#b77b0b", width=2)
    d.ellipse((677, 292, 689, 304), fill="#fff3c0")
    text(d, (705, 298), "D2", f=f_tiny, fill="#ffe2a0", anchor="lm")

    # Pin marks and labels.
    highlight = {
        "top": {
            "D2": ("D2 · RX LED", AMBER, SOFT_AMBER, 124),
            "D4": ("D4 · TX LED", "#0e8fc7", "#e3f4fc", 166),
            "D16": ("D16 · COM1 RX", GREEN, SOFT_GREEN, 124),
            "D17": ("D17 · COM1 TX", GREEN, SOFT_GREEN, 166),
            "D21": ("D21 · COM0 RX", BLUE, SOFT_BLUE, 166),
            "TX0": ("TX0 · COM0 TX", BLUE, SOFT_BLUE, 124),
            "D22": ("D22 · I²C SCL", "#0f7f8c", "#e2f5f7", 166),
            "D23": ("D23 · I²C SDA", "#0f7f8c", "#e2f5f7", 124),
        },
        "bottom": {
            "D32": ("D32 · АКБ/2", "#0f7f8c", "#e2f5f7", 724),
        },
    }

    def draw_pin(cx, cy, label, color=None):
        r = 22 if color else 16
        if color:
            d.ellipse((cx - r, cy - r, cx + r, cy + r), fill="#17212c", outline=color, width=5)
            d.ellipse((cx - 9, cy - 9, cx + 9, cy + 9), fill="#c9d2dc", outline="#6b7885", width=2)
        else:
            d.ellipse((cx - r, cy - r, cx + r, cy + r), fill="#c9d2dc", outline="#6b7885", width=2)
            d.ellipse((cx - 6, cy - 6, cx + 6, cy + 6), fill="#4c5966")

    for i, label in enumerate(top_pins):
        cx = pin_x[i]
        meta = highlight["top"].get(label)
        draw_pin(cx, top_y, label, meta[1] if meta else None)
        if meta:
            caption, color, soft, pill_cy = meta
            tw = d.textlength(caption, font=f_pill)
            half = tw / 2 + 11
            box = (cx - half, pill_cy - 18, cx + half, pill_cy + 18)
            d.line((cx, pill_cy + 18, cx, top_y - 24), fill=color, width=2)
            pill(d, box, caption, f=f_pill, bg=soft, fg=color, outline=color)
        else:
            text(d, (cx, 205), label, f=f_pin, fill="#334155", anchor="mm")

    for i, label in enumerate(bottom_pins):
        cx = pin_x[i]
        meta = highlight["bottom"].get(label)
        draw_pin(cx, bottom_y, label, meta[1] if meta else None)
        if meta:
            caption, color, soft, pill_cy = meta
            tw = d.textlength(caption, font=f_pill)
            half = tw / 2 + 11
            box = (cx - half, pill_cy - 18, cx + half, pill_cy + 18)
            d.line((cx, bottom_y + 24, cx, pill_cy - 18), fill=color, width=2)
            pill(d, box, caption, f=f_pill, bg=soft, fg=color, outline=color)
        else:
            text(d, (cx, 686), label, f=f_pin, fill="#334155", anchor="mm")

    # Right-hand connection cards.
    lx, rx = 1068, 1462
    text(d, (lx, 140), "Куда подключить устройство", f=font("segoeuib.ttf", 22))
    cards = [
        ("COM0", "TCP 8880", BLUE, SOFT_BLUE, [
            ("RX  ESP32 ←", "D21 · GPIO21"),
            ("TX  ESP32 →", "TX0 · GPIO1"),
        ], "Петля COM0: TX0 ↔ D21 (не RX0). TX0 также идёт на CH340C."),
        ("COM1", "TCP 8881", GREEN, SOFT_GREEN, [
            ("RX  ESP32 ←", "D16 · GPIO16 (RX2)"),
            ("TX  ESP32 →", "D17 · GPIO17 (TX2)"),
        ], "UART1 через матрицу выводов; отдельный USB‑UART не нужен."),
        ("I²C", "TCP 8882", "#0f7f8c", "#e2f5f7", [
            ("SDA", "D23 · GPIO23"),
            ("SCL", "D22 · GPIO22"),
        ], "Master: команды TCP 8882 · Sniff: пассивное прослушивание."),
    ]
    y = 186
    for name, port, color, soft, rows, note in cards:
        box = (lx, y, rx, y + 142)
        rounded(d, box, 14, CARD, LINE, 2)
        rounded(d, (lx, y, lx + 8, y + 142), 4, color)
        text(d, (lx + 24, y + 20), name, f=f_card_title, fill=color)
        tw = d.textlength(port, font=f_pill)
        pill(d, (rx - tw - 36, y + 13, rx - 14, y + 43), port, f=f_pill, bg=soft, fg=color)
        for ri, (left, right) in enumerate(rows):
            yy = y + 58 + ri * 26
            text(d, (lx + 24, yy), left, f=f_mono, fill=MUTED)
            text(d, (lx + 144, yy), right, f=f_monob, fill=INK)
        text(d, (lx + 24, y + 114), note, f=f_tiny, fill=MUTED)
        y += 154

    # USB / LEDs / battery card.
    box = (lx, y, rx, y + 180)
    rounded(d, box, 14, CARD, LINE, 2)
    rounded(d, (lx, y, lx + 8, y + 180), 4, SLATE)
    text(d, (lx + 24, y + 15), "USB‑C · светодиоды · АКБ", f=f_card_title, fill=SLATE)
    text(d, (lx + 24, y + 45), "CH340C", f=f_monob, fill=INK)
    text(d, (lx + 132, y + 45), "прошивка · UART0 TX", f=f_mono, fill=MUTED)
    text(d, (lx + 24, y + 69), "D2", f=f_monob, fill=AMBER)
    text(d, (lx + 132, y + 69), "RX: приём UART", f=f_mono, fill=MUTED)
    text(d, (lx + 24, y + 93), "D4", f=f_monob, fill="#0e8fc7")
    text(d, (lx + 132, y + 93), "TX: передача UART", f=f_mono, fill=MUTED)
    text(d, (lx + 24, y + 117), "D32", f=f_monob, fill="#0f7f8c")
    text(d, (lx + 132, y + 117), "вход АКБ через 50/50", f=f_mono, fill=MUTED)
    text(d, (lx + 24, y + 141), "D2=GPIO2 (RX), D4=GPIO4 (TX) · импульс 50 мс", f=f_tiny, fill=MUTED)
    text(d, (lx + 24, y + 157), "D32=GPIO32 ADC1 · 1S LiPo 3,0–4,2 В · до 2,1 В на входе", f=f_tiny, fill=MUTED)

    # Wiring rule box.
    box = (lx, 850, rx, 900)
    rounded(d, box, 12, "#f6f8fb", LINE, 1)
    text(d, (lx + 14, 862), "RX платы ← TX устройства   ·   TX платы → RX устройства", f=f_tiny, fill=INK)
    text(d, (lx + 14, 880), "GND общий · уровни только 3,3 В TTL", f=f_tiny, fill=MUTED)

    text(d, (50, 890), "Остальные GPIO мостом не используются. Не назначайте D15, D12, D5, D0 без учёта strapping‑режимов.", f=f_small, fill=MUTED)
    text(d, (50, 910), "D6–D11 заняты flash · D34–D39 работают только на вход · D2 — RX‑светодиод, D4 — TX‑светодиод", f=f_small, fill=MUTED)
    return im


def field(draw, x, y, w, label, value, *, label_f, value_f, h=42, hint=None, hint_f=None):
    text(draw, (x, y), label, f=label_f, fill="#43516a")
    rounded(draw, (x, y + 22, x + w, y + 22 + h), 8, "#ffffff", "#bcc7d5", 1)
    text(draw, (x + 12, y + 22 + h / 2), value, f=value_f, fill=INK, anchor="lm")
    if hint:
        text(draw, (x, y + 22 + h + 8), hint, f=hint_f, fill=MUTED)


def make_panel_mockup(board_map: Image.Image) -> Image.Image:
    w, h = 1600, 1220
    im = Image.new("RGB", (w, h), BG)
    d = ImageDraw.Draw(im)

    f_h1 = font("segoeuib.ttf", 31)
    f_sub = font("segoeui.ttf", 14)
    f_card = font("segoeuib.ttf", 21)
    f_hint = font("segoeui.ttf", 13)
    f_label = font("seguisb.ttf", 12)
    f_value = font("consola.ttf", 15)
    f_small = font("segoeui.ttf", 12)
    f_badge = font("segoeuib.ttf", 12)
    f_com = font("segoeuib.ttf", 24)

    # Header.
    d.rectangle((0, 0, w, 118), fill=NAVY)
    d.rectangle((0, 114, w, 118), fill="#19a8e0")
    text(d, (30, 30), "ESP32 Serial Bridge", f=f_h1, fill="#ffffff")
    text(d, (32, 75), "3 × UART ↔ TCP · без NMEA и без пересылки между портами", f=f_sub, fill="#c3d7ee")
    pill(d, (1236, 26, 1570, 58), "МАКЕТ ДЛЯ СОГЛАСОВАНИЯ · v1", f=f_badge, bg="#3a2f18", fg="#ffd37e", outline="#b48325")
    text(d, (1570, 84), "Wi‑Fi STA 192.168.1.50 · доступ без пароля", f=f_small, fill="#d7e6f6", anchor="rm")

    # Embedded board map (left) and network card (right).
    map_w, map_h = 990, 620
    map_small = board_map.resize((map_w, map_h), Image.Resampling.LANCZOS)
    im.paste(map_small, (20, 134))

    nx0, ny0, nx1, ny1 = 1030, 140, 1576, 758
    rounded(d, (nx0, ny0, nx1, ny1), 16, CARD, LINE, 2)
    text(d, (nx0 + 22, ny0 + 20), "Сеть и Wi‑Fi", f=f_card)
    text(d, (nx0 + 22, ny0 + 54), "Панель, OTA и резервная AP — без пароля. Пароль ниже нужен только для WPA2‑сети.", f=f_small, fill=MUTED)
    ix, iw = nx0 + 22, nx1 - nx0 - 44
    field(d, ix, ny0 + 88, iw, "Имя устройства / резервной AP", "LK8000", label_f=f_label, value_f=f_value)
    field(d, ix, ny0 + 154, iw, "SSID сети (STA)", "HomeWiFi", label_f=f_label, value_f=f_value)
    field(d, ix, ny0 + 220, iw, "Пароль сети (STA)", "********", label_f=f_label, value_f=f_value,
          hint="«********» оставляет сохранённый ключ WPA2", hint_f=f_small)
    half = (iw - 12) // 2
    field(d, ix, ny0 + 304, half, "Ожидание STA, с", "20", label_f=f_label, value_f=f_value)
    field(d, ix + half + 12, ny0 + 304, half, "Мощность Wi‑Fi, шаги 0,25 дБм", "80", label_f=f_label, value_f=f_value)
    # Checkbox.
    rounded(d, (ix, ny0 + 402, ix + 20, ny0 + 422), 4, BLUE)
    d.line((ix + 5, ny0 + 412, ix + 9, ny0 + 417), fill="#ffffff", width=2)
    d.line((ix + 9, ny0 + 417, ix + 16, ny0 + 407), fill="#ffffff", width=2)
    text(d, (ix + 30, ny0 + 401), "Отключить точку доступа после перезагрузки", f=font("segoeuib.ttf", 14))
    text(d, (ix + 30, ny0 + 424), "AP выключена в штатном режиме; при сбое STA поднимется открытая LK8000.", f=f_small, fill=MUTED)
    rounded(d, (ix, ny0 + 468, ix + iw, ny0 + 524), 10, "#f5f8fc", LINE, 1)
    text(d, (ix + 14, ny0 + 480), "После изменения сети, имени или режима AP/STA:", f=f_small, fill=INK)
    text(d, (ix + 14, ny0 + 499), "«Сохранить» → «Перезагрузить плату».", f=font("segoeuib.ttf", 13), fill=BLUE)
    # Compact save buttons preview.
    rounded(d, (ix, ny0 + 548, ix + 196, ny0 + 586), 8, BLUE)
    text(d, (ix + 98, ny0 + 567), "Сохранить настройки", f=font("segoeuib.ttf", 13), fill="#ffffff", anchor="mm")
    rounded(d, (ix + 208, ny0 + 548, ix + 342, ny0 + 586), 8, "#ffffff", "#b6c2d1", 1)
    text(d, (ix + 275, ny0 + 567), "Перечитать", f=font("segoeui.ttf", 13), fill=INK, anchor="mm")
    rounded(d, (ix + 354, ny0 + 548, ix + iw, ny0 + 586), 8, "#fff1f1", "#d8aaaa", 1)
    text(d, ((ix + 354 + ix + iw) / 2, ny0 + 567), "Перезагрузить", f=font("segoeui.ttf", 13), fill="#8f2929", anchor="mm")

    # Section label for UART cards.
    text(d, (26, 772), "Аппаратные UART", f=f_card)
    text(d, (226, 779), "только прямые пары «UART ↔ TCP» · NMEA‑фильтров и пересылки между портами нет", f=f_small, fill=MUTED)

    uart_cards = [
        ("COM0", "UART0", "RX D21 · TX TX0 (GPIO1)", "8880", "115200", BLUE, SOFT_BLUE,
         "TX0 также подключён к CH340C — прошивка по USB сохраняется."),
        ("COM1", "UART1", "RX D16 (RX2) · TX D17 (TX2)", "8881", "19200", GREEN, SOFT_GREEN,
         "Выводы D16/D17, аппаратный UART1 через матрицу."),
        ("COM2", "UART2", "RX D4 · TX D13", "8882", "19200", PURPLE, SOFT_PURPLE,
         "D15 не назначать: strapping‑пин. D4/D13 свободны."),
    ]
    cy0, ch, cw, gap = 814, 336, 500, 22
    for idx, (name, hw, pins, port, baud, color, soft, note) in enumerate(uart_cards):
        cx0 = 24 + idx * (cw + gap)
        cx1 = cx0 + cw
        rounded(d, (cx0, cy0, cx1, cy0 + ch), 16, CARD, LINE, 2)
        d.rounded_rectangle((cx0, cy0, cx1, cy0 + 8), radius=4, fill=color)
        text(d, (cx0 + 20, cy0 + 20), name, f=f_com, fill=INK)
        text(d, (cx0 + 104, cy0 + 28), hw, f=font("consolab.ttf", 13), fill=color)
        # Port pill top-right.
        pill_text = f"TCP {port} ↔ {hw}"
        tw = d.textlength(pill_text, font=f_badge)
        pill(d, (cx1 - tw - 42, cy0 + 21, cx1 - 18, cy0 + 49), pill_text, f=f_badge, bg=soft, fg=color)
        # Pin badge.
        rounded(d, (cx0 + 20, cy0 + 62, cx1 - 20, cy0 + 92), 8, "#f6f8fb", LINE, 1)
        text(d, (cx0 + 34, cy0 + 77), pins, f=font("consolab.ttf", 14), fill="#2e4058", anchor="lm")
        # Fields, 2 columns.
        fx1, fx2 = cx0 + 20, cx0 + 260
        fw = 220
        field(d, fx1, cy0 + 108, fw, "Скорость, бод", baud, label_f=f_label, value_f=f_value, h=38)
        field(d, fx2, cy0 + 108, fw, "TCP‑порт", port, label_f=f_label, value_f=f_value, h=38)
        field(d, fx1, cy0 + 182, fw, "Биты данных", "8", label_f=f_label, value_f=f_value, h=38)
        field(d, fx2, cy0 + 182, fw, "Стоп‑биты", "1", label_f=f_label, value_f=f_value, h=38)
        # Parity + small mode badge.
        field(d, fx1, cy0 + 254, fw, "Чётность", "N — нет", label_f=f_label, value_f=f_value, h=36)
        text(d, (fx2 + 2, cy0 + 295), f"Только {hw} ↔ TCP {port}", f=f_small, fill=MUTED, anchor="lm")
        # Note outside/inside bottom is tight; put small note just below cards.
        text(d, (cx0 + 4, cy0 + ch + 8), note, f=f_small, fill=MUTED)

    # Footer.
    fy = 1190
    text(d, (26, fy), "Итог макета: карта платы с выносками · только COM0/COM1/COM2 и Wi‑Fi · NMEA, BT‑поля и матрица пересылки удалены.", f=f_small, fill="#40516a")
    text(d, (w - 26, fy), "После согласования — внести в прошивку и панель, перепрошить плату.", f=f_small, fill=MUTED, anchor="ra")
    return im


def make_panel_mockup_v3(board_map: Image.Image) -> Image.Image:
    """Variant with Wi-Fi settings collapsed behind a button."""
    im = make_panel_mockup(board_map)
    d = ImageDraw.Draw(im)

    # Redraw header status badges for the revised mockup.
    d.rectangle((1200, 8, 1596, 108), fill=NAVY)
    pill(d, (1236, 26, 1570, 58), "МАКЕТ ДЛЯ СОГЛАСОВАНИЯ · v2", f=font("segoeuib.ttf", 12),
         bg="#3a2f18", fg="#ffd37e", outline="#b48325")
    text(d, (1570, 84), "Wi‑Fi STA 192.168.1.50 · доступ без пароля", f=font("segoeui.ttf", 12),
         fill="#d7e6f6", anchor="rm")

    # Clear the expanded settings card, keep the board map and bottom UART cards.
    d.rectangle((1024, 132, 1580, 766), fill=BG)

    f_card = font("segoeuib.ttf", 21)
    f_hint = font("segoeui.ttf", 13)
    f_small = font("segoeui.ttf", 12)
    f_badge = font("segoeuib.ttf", 12)
    f_monob = font("consolab.ttf", 15)
    f_button = font("segoeuib.ttf", 15)
    f_label = font("seguisb.ttf", 12)

    # Collapsed Wi-Fi card.
    x0, y0, x1 = 1030, 140, 1576
    rounded(d, (x0, y0, x1, y0 + 250), 16, CARD, LINE, 2)
    text(d, (x0 + 22, y0 + 20), "Wi‑Fi", f=f_card)
    pill(d, (x1 - 158, y0 + 20, x1 - 20, y0 + 48), "STA подключён", f=f_badge,
         bg=SOFT_GREEN, fg=GREEN)
    text(d, (x0 + 22, y0 + 60), "Сеть", f=f_label, fill=MUTED)
    text(d, (x0 + 130, y0 + 58), "HomeWiFi", f=f_monob, fill=INK)
    text(d, (x0 + 22, y0 + 85), "IP‑адрес", f=f_label, fill=MUTED)
    text(d, (x0 + 130, y0 + 83), "192.168.1.50", f=f_monob, fill=INK)
    text(d, (x0 + 22, y0 + 110), "Резервная AP", f=f_label, fill=MUTED)
    text(d, (x0 + 130, y0 + 108), "LK8000 · открытая, без пароля", f=font("consola.ttf", 14), fill=INK)
    rounded(d, (x0 + 22, y0 + 144, x1 - 22, y0 + 190), 10, BLUE)
    text(d, ((x0 + x1) / 2, y0 + 167), "Открыть настройки Wi‑Fi  →", f=f_button, fill="#ffffff", anchor="mm")
    text(d, (x0 + 22, y0 + 204), "SSID, пароль сети, таймаут, мощность и режим AP/STA", f=f_small, fill=MUTED)
    text(d, (x0 + 22, y0 + 222), "скрыты до нажатия кнопки.", f=f_small, fill=MUTED)

    # Proposed terminal viewer entry point.
    ty0 = 408
    rounded(d, (x0, ty0, x1, 758), 16, CARD, LINE, 2)
    text(d, (x0 + 22, ty0 + 18), "Данные из терминалов", f=font("segoeuib.ttf", 20))
    pill(d, (x1 - 138, ty0 + 19, x1 - 20, ty0 + 45), "ПРЕДЛОЖЕНИЕ", f=font("segoeuib.ttf", 10),
         bg=SOFT_AMBER, fg=AMBER)
    text(d, (x0 + 22, ty0 + 53), "Сейчас UART идёт только в TCP. Если нужен просмотр в браузере,", f=f_small, fill=MUTED)
    text(d, (x0 + 22, ty0 + 70), "предлагаю кнопки, открывающие окно терминала выбранного порта:", f=f_small, fill=MUTED)
    terminals = [
        ("COM0", "TCP 8880", BLUE, SOFT_BLUE),
        ("COM1", "TCP 8881", GREEN, SOFT_GREEN),
        ("COM2", "TCP 8882", PURPLE, SOFT_PURPLE),
    ]
    for i, (com, port, color, soft) in enumerate(terminals):
        yy = ty0 + 98 + i * 48
        rounded(d, (x0 + 22, yy, x1 - 22, yy + 38), 9, "#f7f9fc", LINE, 1)
        d.ellipse((x0 + 34, yy + 14, x0 + 44, yy + 24), fill=color)
        text(d, (x0 + 54, yy + 19), f"{com}  ·  {port}", f=font("consolab.ttf", 14), fill=INK, anchor="lm")
        pill(d, (x1 - 130, yy + 6, x1 - 32, yy + 32), "Открыть →", f=f_badge, bg=soft, fg=color)
    text(d, (x0 + 22, ty0 + 252), "Окно покажет поток RX/TX только выбранного UART;", f=f_small, fill=MUTED)
    text(d, (x0 + 22, ty0 + 269), "без смешивания портов и без влияния на TCP‑мост.", f=f_small, fill=MUTED)

    return im


def make_terminal_mockup(panel: Image.Image) -> Image.Image:
    """Show the proposed COM0 terminal modal over the dimmed v2 panel."""
    w, h = panel.size
    base = panel.convert("RGBA")
    shade = Image.new("RGBA", (w, h), (4, 12, 24, 168))
    im = Image.alpha_composite(base, shade)
    d = ImageDraw.Draw(im)

    # Modal geometry and shadow.
    mx0, my0, mx1, my1 = 178, 208, 1422, 1044
    d.rounded_rectangle((mx0 + 14, my0 + 22, mx1 + 14, my1 + 22), radius=28, fill=(0, 0, 0, 105))
    d.rounded_rectangle((mx0, my0, mx1, my1), radius=28, fill="#0e1d31", outline="#314e70", width=2)
    # Accent strip and header.
    d.rounded_rectangle((mx0, my0, mx1, my0 + 9), radius=4, fill=BLUE)
    f_h1 = font("segoeuib.ttf", 30)
    f_sub = font("segoeui.ttf", 15)
    f_badge = font("segoeuib.ttf", 12)
    f_monob = font("consolab.ttf", 16)
    f_mono = font("consola.ttf", 16)
    f_small = font("segoeui.ttf", 13)
    f_label = font("seguisb.ttf", 13)
    f_tab = font("segoeuib.ttf", 15)

    d.ellipse((mx0 + 30, my0 + 42, mx0 + 50, my0 + 62), fill=BLUE)
    text(d, (mx0 + 64, my0 + 34), "Терминал COM0", f=f_h1, fill="#ffffff")
    text(d, (mx0 + 32, my0 + 80), "RX D21  ·  TX TX0 (GPIO1)  ·  115200 8N1  ·  последние 200 строк", f=f_sub, fill="#a9c1dd")
    pill(d, (mx0 + 372, my0 + 42, mx0 + 546, my0 + 74), "TCP 8880 ↔ UART0", f=f_badge, bg="#124a7a", fg="#bfe3ff")
    pill(d, (mx1 - 176, my0 + 34, mx1 - 28, my0 + 64), "МАКЕТ ОКНА", f=f_badge, bg="#45330e", fg="#ffd37e", outline="#a97a20")
    # Close.
    d.ellipse((mx1 - 72, my0 + 76, mx1 - 30, my0 + 118), fill="#243955", outline="#426286", width=1)
    text(d, (mx1 - 51, my0 + 95), "×", f=font("segoeui.ttf", 26), fill="#e2edf9", anchor="mm")
    text(d, (mx1 - 88, my0 + 97), "Закрыть", f=f_small, fill="#a9c1dd", anchor="rm")

    # Tabs.
    tabs_y = my0 + 126
    for i, (name, color) in enumerate((("COM0", BLUE), ("COM1", GREEN), ("COM2", PURPLE))):
        tx = mx0 + 32 + i * 136
        active = i == 0
        if active:
            d.rounded_rectangle((tx, tabs_y, tx + 120, tabs_y + 42), radius=9, fill="#193b60", outline="#2e5f90", width=1)
            d.rectangle((tx + 22, tabs_y + 38, tx + 98, tabs_y + 42), fill=color)
            text(d, (tx + 60, tabs_y + 19), name, f=f_tab, fill="#ffffff", anchor="mm")
        else:
            text(d, (tx + 60, tabs_y + 20), name, f=f_tab, fill="#86a0bc", anchor="mm")

    # Toolbar.
    tool_y = tabs_y + 62
    d.rounded_rectangle((mx0 + 32, tool_y, mx0 + 248, tool_y + 38), radius=10, fill="#142942", outline="#294969", width=1)
    for i, label in enumerate(("Всё", "RX", "TX")):
        bx = mx0 + 38 + i * 68
        if i == 0:
            d.rounded_rectangle((bx, tool_y + 5, bx + 64, tool_y + 33), radius=7, fill="#2d5f92")
            text(d, (bx + 32, tool_y + 19), label, f=f_badge, fill="#ffffff", anchor="mm")
        else:
            text(d, (bx + 32, tool_y + 19), label, f=f_badge, fill="#a9c1dd", anchor="mm")

    # Right-side controls.
    # Checkbox "Автопрокрутка".
    cx = mx1 - 520
    d.rounded_rectangle((cx, tool_y + 9, cx + 20, tool_y + 29), radius=4, fill=BLUE)
    d.line((cx + 5, tool_y + 19, cx + 9, tool_y + 24), fill="#ffffff", width=2)
    d.line((cx + 9, tool_y + 24, cx + 16, tool_y + 13), fill="#ffffff", width=2)
    text(d, (cx + 29, tool_y + 8), "Автопрокрутка", f=f_label, fill="#dbe8f5")
    # Buttons Pause / Clear.
    for label, bx0, bx1, fill in (
        ("Пауза", mx1 - 348, mx1 - 228, "#1d3b5c"),
        ("Очистить", mx1 - 216, mx1 - 90, "#1d3b5c"),
    ):
        d.rounded_rectangle((bx0, tool_y + 1, bx1, tool_y + 37), radius=8, fill=fill, outline="#3a6088", width=1)
        text(d, ((bx0 + bx1) / 2, tool_y + 19), label, f=f_label, fill="#e5f0fb", anchor="mm")

    # Terminal viewport.
    vx0, vy0, vx1, vy1 = mx0 + 32, tool_y + 56, mx1 - 32, my1 - 130
    d.rounded_rectangle((vx0, vy0, vx1, vy1), radius=14, fill="#07111e", outline="#1d3855", width=2)
    # Legend top-right inside viewport.
    text(d, (vx1 - 22, vy0 + 17), "ПРИМЕР ПОТОКА", f=f_badge, fill="#547294", anchor="rm")
    text(d, (vx0 + 22, vy0 + 17), "время", f=f_small, fill="#547294")
    text(d, (vx0 + 158, vy0 + 17), "направление", f=f_small, fill="#547294")
    text(d, (vx0 + 288, vy0 + 17), "данные", f=f_small, fill="#547294")
    d.line((vx0 + 18, vy0 + 42, vx1 - 18, vy0 + 42), fill="#152b43", width=1)

    rows = [
        ("12:41:07.218", "RX", "← D21", "STATUS: READY", "#55d7a0"),
        ("12:41:07.245", "TX", "→ TX0", "PING", "#f3b64b"),
        ("12:41:07.301", "RX", "← D21", "PONG", "#55d7a0"),
        ("12:41:07.512", "RX", "← D21", "TEMP=23.7C  HUM=41%", "#55d7a0"),
        ("12:41:08.004", "TX", "→ TX0", "GET_STATUS", "#f3b64b"),
        ("12:41:08.061", "RX", "← D21", "OK  uptime=142s  errors=0", "#55d7a0"),
        ("12:41:08.812", "TX", "→ TX0", "SET_LED=1", "#f3b64b"),
        ("12:41:08.866", "RX", "← D21", "ACK", "#55d7a0"),
        ("12:41:09.120", "RX", "← D21", "WAITING_FOR_DATA…", "#55d7a0"),
    ]
    ly = vy0 + 62
    for idx, (ts, direction, arrow, payload, color) in enumerate(rows):
        text(d, (vx0 + 22, ly), ts, f=f_mono, fill="#6e8ba9")
        # Direction badge.
        badge_bg = "#0c3a2e" if direction == "RX" else "#49330f"
        d.rounded_rectangle((vx0 + 160, ly - 3, vx0 + 206, ly + 23), radius=5, fill=badge_bg)
        text(d, (vx0 + 183, ly + 10), direction, f=font("consolab.ttf", 12), fill=color, anchor="mm")
        text(d, (vx0 + 218, ly), arrow, f=font("consola.ttf", 14), fill="#7f9ab7")
        text(d, (vx0 + 302, ly), payload, f=f_mono, fill="#e5f2ff" if direction == "RX" else "#ffe1aa")
        ly += 38
    # Blinking cursor hint.
    d.rectangle((vx0 + 302, ly - 4, vx0 + 316, ly + 19), fill="#55d7a0")
    text(d, (vx0 + 326, ly - 2), "ожидание следующего байта", f=f_small, fill="#547294")

    # Footer explanatory block.
    fy = my1 - 100
    d.rounded_rectangle((vx0, fy, vx1, fy + 76), radius=12, fill="#132942", outline="#27496b", width=1)
    text(d, (vx0 + 18, fy + 14), "Просмотр пассивный: поток одновременно уходит TCP‑клиентам порта 8880, монитор ничего не отправляет в UART.", f=f_small, fill="#cfe1f5")
    text(d, (vx0 + 18, fy + 38), "Фильтр меняет только отображение. «Очистить» очищает окно, «Пауза» останавливает прокрутку; данные продолжают идти в TCP.", f=f_small, fill="#9db8d3")
    text(d, (vx0 + 18, fy + 59), "Esc или × закрывают окно; мост и TCP‑клиенты продолжают работать.", f=f_small, fill="#7f9bb8")

    return im.convert("RGB")


def make_terminal_page_mockup() -> Image.Image:
    """Full-browser-page terminal preview (not a modal)."""
    w, h = 1600, 1000
    im = Image.new("RGB", (w, h), "#07111e")
    d = ImageDraw.Draw(im)

    f_top = font("segoeuib.ttf", 21)
    f_tab = font("segoeuib.ttf", 17)
    f_bold18 = font("segoeuib.ttf", 18)
    f_small = font("segoeui.ttf", 13)
    f_14 = font("segoeui.ttf", 14)
    f_label = font("seguisb.ttf", 13)
    f_badge = font("segoeuib.ttf", 12)
    f_mono = font("consola.ttf", 17)
    f_monob = font("consolab.ttf", 17)
    f_arrow = font("consola.ttf", 15)

    # Top app bar.
    d.rectangle((0, 0, w, 64), fill="#0b1a2d")
    d.line((0, 63, w, 63), fill="#1d3652", width=1)
    rounded(d, (24, 14, 176, 50), 9, "#183452", "#355b84", 1)
    text(d, (100, 32), "←  К панели", f=font("segoeuib.ttf", 14), fill="#e4f0fc", anchor="mm")
    text(d, (202, 31), "Терминал UART", f=f_top, fill="#ffffff", anchor="lm")
    text(d, (426, 33), "ESP32 Serial Bridge", f=f_14, fill="#7f9dbb", anchor="lm")
    pill(d, (1388, 18, 1466, 46), "МАКЕТ", f=f_badge, bg="#45330e", fg="#ffd37e", outline="#a97a20")
    text(d, (1576, 32), "STA 192.168.1.50", f=f_14, fill="#b9cfe5", anchor="rm")

    # Port tabs.
    d.rectangle((0, 64, w, 124), fill="#0d2037")
    tabs = [("COM0", BLUE, True), ("COM1", GREEN, False), ("COM2", PURPLE, False)]
    for i, (name, color, active) in enumerate(tabs):
        tx0 = 24 + i * 164
        if active:
            rounded(d, (tx0, 77, tx0 + 146, 117), 10, "#1a4069", "#33638f", 1)
            d.ellipse((tx0 + 16, 92, tx0 + 28, 104), fill=color)
            text(d, (tx0 + 84, 97), name, f=f_tab, fill="#ffffff", anchor="mm")
        else:
            d.ellipse((tx0 + 16, 93, tx0 + 26, 103), fill=color)
            text(d, (tx0 + 84, 97), name, f=f_tab, fill="#8ca8c4", anchor="mm")
    pill(d, (1334, 79, 1576, 115), "TCP 8880 ↔ UART0", f=f_badge, bg="#124a7a", fg="#bfe3ff")

    # Port information strip.
    d.rectangle((0, 124, w, 184), fill="#0b1c30")
    d.line((0, 183, w, 183), fill="#18324d", width=1)
    d.ellipse((30, 147, 44, 161), fill=BLUE)
    text(d, (56, 153), "COM0", f=f_bold18, fill="#ffffff", anchor="lm")
    text(d, (132, 154), "UART0", f=f_label, fill="#78a4cf", anchor="lm")
    text(d, (230, 154), "RX D21   ·   TX TX0 (GPIO1)   ·   115200 8N1", f=font("consola.ttf", 16), fill="#c5d9ed", anchor="lm")
    d.ellipse((1350, 148, 1360, 158), fill="#55d7a0")
    text(d, (1574, 154), "Поток активен", f=f_14, fill="#7de3b7", anchor="rm")

    # Toolbar.
    d.rectangle((0, 184, w, 246), fill="#0a182a")
    d.line((0, 245, w, 245), fill="#18324d", width=1)
    d.rounded_rectangle((24, 197, 256, 233), radius=9, fill="#142942", outline="#294969", width=1)
    for i, label in enumerate(("Всё", "RX", "TX")):
        bx = 30 + i * 74
        if i == 0:
            d.rounded_rectangle((bx, 202, bx + 68, 228), radius=6, fill="#2d5f92")
            text(d, (bx + 34, 215), label, f=f_badge, fill="#ffffff", anchor="mm")
        else:
            text(d, (bx + 34, 215), label, f=f_badge, fill="#a9c1dd", anchor="mm")
    # Checkbox.
    d.rounded_rectangle((284, 206, 304, 226), radius=4, fill=BLUE)
    d.line((289, 216, 293, 221), fill="#ffffff", width=2)
    d.line((293, 221, 300, 210), fill="#ffffff", width=2)
    text(d, (314, 204), "Автопрокрутка", f=f_label, fill="#dbe8f5")
    for label, bx0, bx1 in (("Пауза", 482, 592), ("Очистить", 606, 734), ("Скачать .txt", 748, 910)):
        fill = "#1d3b5c" if label != "Пауза" else "#254c73"
        d.rounded_rectangle((bx0, 199, bx1, 233), radius=8, fill=fill, outline="#3a6088", width=1)
        text(d, ((bx0 + bx1) / 2, 216), label, f=f_label, fill="#e5f0fb", anchor="mm")
    text(d, (1576, 216), "Показаны последние 200 строк", f=f_small, fill="#6f8ba8", anchor="rm")

    # Terminal viewport fills the browser page.
    vx0, vy0, vx1, vy1 = 24, 262, 1576, 940
    rounded(d, (vx0, vy0, vx1, vy1), 14, "#050d18", "#1d3855", 2)
    text(d, (vx0 + 26, vy0 + 21), "время", f=f_small, fill="#547294", anchor="lm")
    text(d, (vx0 + 168, vy0 + 21), "направление", f=f_small, fill="#547294", anchor="lm")
    text(d, (vx0 + 324, vy0 + 21), "данные", f=f_small, fill="#547294", anchor="lm")
    text(d, (vx1 - 38, vy0 + 21), "ПРИМЕР ПОТОКА", f=f_badge, fill="#547294", anchor="rm")
    d.line((vx0 + 20, vy0 + 42, vx1 - 20, vy0 + 42), fill="#152b43", width=1)

    rows = [
        ("12:41:07.218", "RX", "← D21", "STATUS: READY", "#55d7a0"),
        ("12:41:07.245", "TX", "→ TX0", "PING", "#f3b64b"),
        ("12:41:07.301", "RX", "← D21", "PONG", "#55d7a0"),
        ("12:41:07.512", "RX", "← D21", "TEMP=23.7C  HUM=41%", "#55d7a0"),
        ("12:41:08.004", "TX", "→ TX0", "GET_STATUS", "#f3b64b"),
        ("12:41:08.061", "RX", "← D21", "OK  uptime=142s  errors=0", "#55d7a0"),
        ("12:41:08.812", "TX", "→ TX0", "SET_LED=1", "#f3b64b"),
        ("12:41:08.866", "RX", "← D21", "ACK", "#55d7a0"),
        ("12:41:09.120", "RX", "← D21", "READY", "#55d7a0"),
        ("12:41:09.374", "RX", "← D21", "TEMP=23.8C", "#55d7a0"),
        ("12:41:09.620", "RX", "← D21", "WAITING_FOR_DATA…", "#55d7a0"),
    ]
    ly = vy0 + 62
    for ts, direction, arrow, payload, color in rows:
        text(d, (vx0 + 26, ly), ts, f=f_mono, fill="#6e8ba9")
        badge_bg = "#0c3a2e" if direction == "RX" else "#49330f"
        d.rounded_rectangle((vx0 + 168, ly - 4, vx0 + 218, ly + 24), radius=5, fill=badge_bg)
        text(d, (vx0 + 193, ly + 10), direction, f=font("consolab.ttf", 13), fill=color, anchor="mm")
        text(d, (vx0 + 232, ly), arrow, f=f_arrow, fill="#7f9ab7")
        text(d, (vx0 + 324, ly), payload, f=f_mono, fill="#e5f2ff" if direction == "RX" else "#ffe1aa")
        ly += 44
    # Cursor and line count.
    d.rectangle((vx0 + 324, ly - 4, vx0 + 338, ly + 20), fill="#55d7a0")
    text(d, (vx0 + 350, ly - 2), "ожидание следующего байта", f=f_small, fill="#547294")
    text(d, (vx0 + 26, vy1 - 23), "строк: 11   ·   RX: 8   ·   TX: 3", f=f_small, fill="#557594", anchor="lm")
    # Scroll track.
    d.rounded_rectangle((vx1 - 24, vy0 + 56, vx1 - 12, vy1 - 18), radius=6, fill="#0f2238")
    d.rounded_rectangle((vx1 - 24, vy1 - 190, vx1 - 12, vy1 - 34), radius=6, fill="#35597f")

    # Footer help strip.
    text(d, (28, 965), "Просмотр пассивный: данные одновременно уходят TCP‑клиентам порта 8880. Монитор не отправляет ничего в UART.", f=f_14, fill="#a9c1dd", anchor="lm")
    text(d, (w - 28, 965), "Esc — назад в панель   ·   данные не прерываются", f=f_14, fill="#6f8ba8", anchor="rm")
    return im


def main():
    OUT.mkdir(exist_ok=True)
    board = make_board_map()
    board.save(OUT / "board-map.png", optimize=True)
    panel = make_panel_mockup(board)
    panel.save(OUT / "panel-layout-v2.png", optimize=True)
    panel_v3 = make_panel_mockup_v3(board)
    panel_v3.save(OUT / "panel-layout-v3.png", optimize=True)
    terminal = make_terminal_mockup(panel_v3)
    terminal.save(OUT / "terminal-window-mockup.png", optimize=True)
    terminal_page = make_terminal_page_mockup()
    terminal_page.save(OUT / "terminal-fullscreen-mockup.png", optimize=True)
    print("board-map.png", board.size)
    print("panel-layout-v2.png", panel.size)
    print("panel-layout-v3.png", panel_v3.size)
    print("terminal-window-mockup.png", terminal.size)
    print("terminal-fullscreen-mockup.png", terminal_page.size)


if __name__ == "__main__":
    main()
