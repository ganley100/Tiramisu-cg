#!/usr/bin/env python3
"""Every distinct Steam banner (header.jpg) the Internet Archive saved for an
app, oldest first, as one labelled contact sheet - the same search the app
does for an older build (cover_art.cpp archived_header_url).
  archive_banners.py OUT.png APPID[:Name] ...
"""
import io, sys, time, urllib.request
from PIL import Image, ImageDraw, ImageFont

HOSTS = ["cdn.akamai.steamstatic.com/steam/apps/", "steamcdn-a.akamaihd.net/steam/apps/",
         "cdn.cloudflare.steamstatic.com/steam/apps/", "cdn.edgecast.steamstatic.com/steam/apps/",
         "shared.akamai.steamstatic.com/store_item_assets/steam/apps/",
         "shared.fastly.steamstatic.com/store_item_assets/steam/apps/",
         "shared.cloudflare.steamstatic.com/store_item_assets/steam/apps/"]

def get(url, tries=4):
    for i in range(tries):
        try:
            with urllib.request.urlopen(url, timeout=60) as r:
                return r.read()
        except Exception as e:
            print("  retry", i, url[:90], e, file=sys.stderr)
            time.sleep(3 + 3 * i)
    return None

def banners(appid):
    snaps = []
    for h in HOSTS:
        q = (f"https://web.archive.org/cdx/search/cdx?url={h}{appid}/&matchType=prefix"
             "&filter=statuscode:200&filter=original:.*/header%5C.jpg.*"
             "&fl=timestamp,original,digest&collapse=digest")
        body = get(q)
        for line in (body or b"").decode().splitlines():
            p = line.split()
            if len(p) == 3:
                snaps.append(p)
    snaps.sort()
    out, seen = [], set()
    for ts, orig, dig in snaps:
        if dig in seen:
            continue
        data = get(f"https://web.archive.org/web/{ts}id_/{orig}")
        if not data:
            continue
        try:
            im = Image.open(io.BytesIO(data)).convert("RGB")
        except Exception:
            continue
        # the same picture saved again (other host / re-encode): skip
        small = im.resize((16, 8)).tobytes()
        if any(sum(abs(a - b) for a, b in zip(small, s)) < 16 * 8 * 3 * 6 for _, s, _ in out):
            seen.add(dig)
            continue
        seen.add(dig)
        # Steam's upload time in ?t=<unix>, when the address has one
        if "?t=" in orig:
            try:
                up = time.strftime("%Y%m%d%H%M%S", time.gmtime(int(orig.split("?t=")[1][:10])))
                ts = min(ts, up)
            except ValueError:
                pass
        out.append((ts, small, im))
        print(f"{appid} {ts[:8]} {orig}")
    out.sort(key=lambda b: b[0])
    return out

def main():
    path, apps = sys.argv[1], sys.argv[2:]
    rows = []
    for a in apps:
        appid, _, name = a.partition(":")
        rows.append((name or appid, banners(appid)))
    W, H, pad, lab = 460, 215, 16, 34
    cols = max(1, max(len(b) for _, b in rows))
    cols = min(cols, 5)
    total_rows = sum(max(1, (len(b) + cols - 1) // cols) for _, b in rows)
    sheet = Image.new("RGB", (pad + cols * (W + pad), len(rows) * 50 + total_rows * (H + lab + pad) + pad),
                      (27, 40, 56))
    d = ImageDraw.Draw(sheet)
    try:
        big = ImageFont.truetype("DejaVuSans-Bold.ttf", 28)
        small = ImageFont.truetype("DejaVuSans.ttf", 20)
    except Exception:
        big = small = ImageFont.load_default()
    y = pad
    for name, bs in rows:
        d.text((pad, y), f"{name} - Steam banners by date (upload time, else date saved)", fill=(255, 255, 255), font=big)
        y += 50
        if not bs:
            d.text((pad, y), "(none saved)", fill=(200, 200, 200), font=small)
            y += H + lab + pad
            continue
        for i, (ts, _, im) in enumerate(bs):
            c, r = i % cols, i // cols
            x = pad + c * (W + pad)
            yy = y + r * (H + lab + pad)
            sheet.paste(im.resize((W, H)), (x, yy))
            d.text((x, yy + H + 6), f"{ts[0:4]}-{ts[4:6]}-{ts[6:8]}", fill=(199, 213, 224), font=small)
        y += ((len(bs) + cols - 1) // cols) * (H + lab + pad)
    sheet.save(path)
    print("saved", path)

main()
