from pathlib import Path
from PIL import Image, ImageFont, ImageDraw
import subprocess
root=Path(__file__).resolve().parent
out=root.parent/"console"/"generated"
out.mkdir(exist_ok=True)
subprocess.run(["rsvg-convert","-w","1024","-h","1024","-b","#181b25",str(root/"connected.svg"),"-o",str(out/"master.png")],check=True)
im=Image.open(out/"master.png").convert("RGB")
im.resize((256,256),Image.Resampling.LANCZOS).save(out/"icon.jpg",quality=95)
logo=im.resize((40,40),Image.Resampling.LANCZOS)
font=ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",11)
lines=[]
for c in range(32,127):
    glyph=Image.new("L",(8,12))
    ImageDraw.Draw(glyph).text((0,-2),chr(c),font=font,fill=255)
    lines.append("{"+",".join(str(sum((128>>x) for x in range(8) if glyph.getpixel((x,y))>100)) for y in range(12))+"}")
(out/"brand_pixels.hpp").write_text("#pragma once\n#include <cstdint>\nstatic constexpr uint32_t brand_logo[]={"+",".join(hex((r<<16)|(g<<8)|b) for r,g,b in logo.getdata())+"};\nstatic constexpr uint8_t brand_font[95][12]={"+",".join(lines)+"};\n")
