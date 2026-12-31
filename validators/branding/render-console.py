from pathlib import Path
from PIL import Image
import subprocess

root = Path(__file__).resolve().parent
out = root.parent / "console" / "generated"
out.mkdir(exist_ok=True)
subprocess.run(["rsvg-convert", "-w", "1024", "-h", "1024", "-b", "#181b25",
                str(root / "connected.svg"), "-o", str(out / "master.png")], check=True)
im = Image.open(out / "master.png").convert("RGB")
im.resize((256, 256), Image.Resampling.LANCZOS).save(out / "icon.jpg", quality=95)
# 156 physical pixels at 1080p, 104 at 720p. Text is rasterized directly at
# native resolution by FreeType, not generated as a miniature bitmap font.
logos = []
for size in (104, 156):
    logo = im.resize((size, size), Image.Resampling.LANCZOS)
    logos.append("static constexpr uint32_t brand_logo_" + str(size) + "[]={" +
                 ",".join(hex((r << 16) | (g << 8) | b) for r, g, b in logo.getdata()) + "};")
(out / "brand_pixels.hpp").write_text("#pragma once\n#include <cstdint>\n" + "\n".join(logos) + "\n")
