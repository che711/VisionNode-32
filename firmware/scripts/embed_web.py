# PlatformIO pre-script: сжимает web/index.html в gzip и кладёт в src/web_index.h.
# Файл перезаписывается только при изменении страницы, поэтому лишней пересборки нет.
# Можно запустить и вручную: python3 scripts/embed_web.py

import gzip
import io
import os

try:
    Import("env")  # noqa: F821 — определено в SCons
    PROJECT_DIR = env.subst("$PROJECT_DIR")  # noqa: F821
except NameError:
    PROJECT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def embed():
    src = os.path.join(PROJECT_DIR, "web", "index.html")
    dst = os.path.join(PROJECT_DIR, "src", "web_index.h")
    with open(src, "rb") as f:
        raw = f.read()

    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=9, mtime=0) as gz:
        gz.write(raw)
    data = buf.getvalue()

    rows = []
    for i in range(0, len(data), 24):
        rows.append("  " + ",".join("0x%02x" % b for b in data[i:i + 24]) + ",")
    text = (
        "// Сгенерировано scripts/embed_web.py из web/index.html — правьте страницу, а не этот файл.\n"
        "#pragma once\n"
        "#include <stddef.h>\n"
        "#include <stdint.h>\n\n"
        "static const uint8_t INDEX_HTML_GZ[] = {\n"
        + "\n".join(rows)
        + "\n};\n"
        "static const size_t INDEX_HTML_GZ_LEN = sizeof(INDEX_HTML_GZ);\n"
    )

    old = None
    if os.path.exists(dst):
        with open(dst, encoding="utf-8") as f:
            old = f.read()
    if old != text:
        with open(dst, "w", encoding="utf-8") as f:
            f.write(text)
        print("embed_web: web/index.html -> src/web_index.h")


embed()
