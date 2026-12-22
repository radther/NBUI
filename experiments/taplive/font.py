"""Optional rebuild of the bundled ASCII atlas with Pillow and DejaVu Sans Mono."""
from PIL import Image, ImageDraw, ImageFont
font=ImageFont.truetype("DejaVuSansMono.ttf",38)
atlas=Image.new("RGB",(16*24,6*48))
draw=ImageDraw.Draw(atlas)
for i in range(95):
    draw.text((i%16*24+12,i//16*48+36),chr(i+32),font=font,anchor="ms",fill="white")
atlas.save("font.bmp")
