"""make_icon.py [game folder]: the program icon, made from the user's own disc: the Z badge on Battle Mode's orange menu.

Reads USRDIR/ARENA.MPK, writes icon.jpg (256x256, the Switch title and programs) and icon.ico (Windows) into the game
folder. Game artwork: stays local. Needs Pillow."""
import io, os, struct, sys
from PIL import Image, ImageChops, ImageFilter
G = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'game')
f = open(os.path.join(G, 'dev_bdvd', 'PS3_GAME', 'USRDIR', 'ARENA.MPK'), 'rb')
def entries(base):
    """NPAK: 16 bytes of head (count last), then 48 a file: name[32], hash, offset, size, type"""
    f.seek(base); h = f.read(16); assert h[:4] == b'NPAK'; n = struct.unpack('>I', h[12:])[0]; t = f.read(48 * n)
    for i in range(0, 48 * n, 48):
        o, s = struct.unpack('>2I', t[i + 36:i + 44]); yield t[i:i + 32].split(b'\0')[0].decode('latin1'), base + o, s
def texture(pack, name):
    for p, o, _ in entries(0):
        if p != pack: continue
        for q, a, s in entries(o):
            if q != name: continue
            f.seek(a); d = f.read(s); w, h = struct.unpack('>HH', d[32:36]); assert d[24] & 0x9f == 0x88   # DXT5
            H = bytearray(128); H[:4] = b'DDS '; struct.pack_into('<7I', H, 4, 124, 0x1007, h, w, 0, 0, 1)
            struct.pack_into('<II4s', H, 76, 32, 4, b'DXT5'); struct.pack_into('<I', H, 108, 0x1000)
            return Image.open(io.BytesIO(bytes(H) + d[128:])).convert('RGBA')
    sys.exit(f'{pack}/{name} is not in ARENA.MPK')
N = 1024
star, z, menu = texture('gui', 'logo'), texture('gui', 'logo_z'), texture('gui_main_menu_ps3', 'background_main_menu')
gold = ImageChops.multiply(star.convert('RGB'), Image.new('RGB', star.size, (255, 208, 12))).convert('RGBA')
gold.putalpha(star.getchannel('A')); gold.alpha_composite(z)
badge = gold.convert('RGBa').resize((920, 920), Image.LANCZOS).convert('RGBA'); at = (N - 920) // 2
icon = menu.crop((512, 0, 1024, 512)).convert('RGB').resize((N, N), Image.LANCZOS).convert('RGBA')
m = Image.new('L', (N, N), 0); m.paste(badge.getchannel('A'), (at, at + 18))
icon.paste((0, 0, 0, 255), (0, 0, N, N), m.filter(ImageFilter.GaussianBlur(22)).point(lambda v: int(v * .55)))
icon.alpha_composite(badge, (at, at)); icon = icon.convert('RGB')
# The Switch wants a baseline JPEG without extras.
icon.resize((256, 256), Image.LANCZOS).save(os.path.join(G, 'icon.jpg'), quality=95, subsampling=0, progressive=False)
sizes = (256, 128, 64, 48, 40, 32, 24, 20, 16)
im = [icon.resize((s, s), Image.LANCZOS).convert('RGBA') for s in sizes]
im[0].save(os.path.join(G, 'icon.ico'), sizes=[(s, s) for s in sizes], append_images=im[1:])
print('icon.jpg and icon.ico written to', os.path.normpath(G))
