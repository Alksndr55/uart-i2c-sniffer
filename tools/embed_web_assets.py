#!/usr/bin/env python3
"""Generate C byte arrays for the ESP-IDF web-UI fallback from ../data."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "idf" / "src"
ASSETS = [
    ("index.htm", "asset_index_htm"),
    ("terminal.htm", "asset_terminal_htm"),
    ("restart.htm", "asset_restart_htm"),
    ("board-map.png", "asset_board_map_png"),
]


def main() -> None:
    header = ["#pragma once", "#include <stddef.h>", ""]
    source = ['#include "web_assets.h"', ""]
    for filename, symbol in ASSETS:
        data = (ROOT / "data" / filename).read_bytes()
        header.append(f"extern const unsigned char {symbol}[];")
        header.append(f"extern const size_t {symbol}_len;")
        source.append(f"const unsigned char {symbol}[] = {{")
        for i in range(0, len(data), 16):
            source.append("    " + ",".join(str(b) for b in data[i:i + 16]) + ",")
        source.append("};")
        source.append(f"const size_t {symbol}_len = {len(data)};")
        source.append("")
    (OUT / "web_assets.h").write_text("\n".join(header) + "\n", encoding="ascii")
    (OUT / "web_assets.c").write_text("\n".join(source) + "\n", encoding="ascii")
    print("generated", OUT / "web_assets.c", (OUT / "web_assets.c").stat().st_size, "bytes")


if __name__ == "__main__":
    main()
