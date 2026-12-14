"""Generate unified NashDesk brand logo, Windows multi-resolution .ico, and Android adaptive/legacy icons."""

from __future__ import annotations

from pathlib import Path
from PIL import Image, ImageDraw


REPO_ROOT = Path(__file__).resolve().parent.parent
ASSETS_DIR = REPO_ROOT / "assets"
RES_DIR = REPO_ROOT / "client-android" / "app" / "src" / "main" / "res"

NAVY = (10, 22, 40, 255)         # #0A1628
CHARCOAL = (24, 38, 62, 255)     # #18263E
BLUE = (45, 108, 223, 255)       # #2D6CDF
BLUE_LIGHT = (102, 163, 255, 255)# #66A3FF
GOLD = (201, 168, 76, 255)       # #C9A84C
GOLD_BRIGHT = (232, 199, 107, 255)
WHITE = (232, 236, 241, 255)     # #E8ECF1
SCREEN_DARK = (16, 33, 59, 255)  # #10213B


def s(val: float, scale: float) -> float:
    return val * scale


def draw_mark_on_canvas(draw: ImageDraw.ImageDraw, size: int, padding_units: float = 0.0) -> None:
    """Draw the NashDesk extended-monitor + wireless phone mark centered on a 24x24 virtual grid."""
    grid = 24.0 + 2.0 * padding_units
    sc = size / grid
    ox = padding_units * sc
    oy = padding_units * sc

    def rect(x0: float, y0: float, x1: float, y1: float) -> list[float]:
        return [ox + s(x0, sc), oy + s(y0, sc), ox + s(x1, sc), oy + s(y1, sc)]

    # Desktop monitor outer bezel (left/back)
    draw.rounded_rectangle(rect(2.2, 4.4, 17.6, 15.6), radius=s(1.5, sc), fill=BLUE)
    # Monitor dark inner screen
    draw.rounded_rectangle(rect(3.3, 5.5, 16.5, 14.3), radius=s(0.8, sc), fill=SCREEN_DARK)
    # Subtle window/extension highlight bar inside monitor
    draw.rounded_rectangle(rect(4.4, 6.7, 11.4, 8.1), radius=s(0.45, sc), fill=BLUE_LIGHT)
    draw.rounded_rectangle(rect(4.4, 9.1, 9.4, 10.2), radius=s(0.4, sc), fill=(72, 128, 214, 210))
    # Monitor neck & stand
    draw.rectangle(rect(8.6, 15.5, 11.2, 17.7), fill=BLUE)
    draw.rounded_rectangle(rect(6.4, 17.4, 13.4, 18.8), radius=s(0.65, sc), fill=BLUE_LIGHT)

    # Cutout gap around overlapping smartphone for high-contrast separation even at 16x16
    draw.rounded_rectangle(rect(13.0, 6.5, 22.4, 20.6), radius=s(2.1, sc), fill=NAVY)

    # Smartphone body (gold accent frame)
    draw.rounded_rectangle(rect(13.8, 7.3, 21.6, 19.8), radius=s(1.6, sc), fill=GOLD)
    # Smartphone inner AMOLED screen
    draw.rounded_rectangle(rect(14.7, 8.2, 20.7, 18.9), radius=s(1.0, sc), fill=SCREEN_DARK)
    # AMOLED top punch-hole dot
    draw.ellipse(rect(17.25, 8.65, 18.15, 9.55), fill=GOLD_BRIGHT)
    # Extending display tiles inside phone screen (cleanly above & below extension arrow)
    draw.rounded_rectangle(rect(15.6, 10.1, 19.8, 11.4), radius=s(0.45, sc), fill=GOLD_BRIGHT)
    draw.rounded_rectangle(rect(15.6, 15.2, 18.9, 16.3), radius=s(0.4, sc), fill=BLUE_LIGHT)

    # Directional extension bridge arrow from monitor across bezel into phone screen
    draw.rounded_rectangle(rect(10.5, 12.2, 14.9, 13.5), radius=s(0.5, sc), fill=WHITE)
    draw.polygon(
        [
            (ox + s(14.3, sc), oy + s(11.1, sc)),
            (ox + s(16.9, sc), oy + s(12.85, sc)),
            (ox + s(14.3, sc), oy + s(14.6, sc)),
        ],
        fill=WHITE,
    )


def render_app_icon(target_size: int, round_mask: bool = False) -> Image.Image:
    ss = 4
    hi = target_size * ss
    img = Image.new("RGBA", (hi, hi), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    # Dark moody navy badge with subtle blue rim
    margin = hi * 0.04
    radius = hi * 0.5 if round_mask else hi * 0.22
    draw.rounded_rectangle(
        [margin, margin, hi - margin, hi - margin],
        radius=radius,
        fill=NAVY,
        outline=(45, 108, 223, 200),
        width=max(2, int(hi * 0.015)),
    )

    # Subtle inner radial-style glow highlight rectangle
    inner = hi * 0.065
    draw.rounded_rectangle(
        [inner, inner, hi - inner, hi - inner],
        radius=radius * 0.90,
        fill=CHARCOAL,
    )

    draw_mark_on_canvas(draw, hi, padding_units=2.4)

    if round_mask:
        mask = Image.new("L", (hi, hi), 0)
        mdraw = ImageDraw.Draw(mask)
        mdraw.ellipse([margin, margin, hi - margin, hi - margin], fill=255)
        img.putalpha(Image.composite(img.getchannel("A"), Image.new("L", (hi, hi), 0), mask))

    return img.resize((target_size, target_size), Image.Resampling.LANCZOS)


def render_inline_mark(target_size: int) -> Image.Image:
    ss = 4
    hi = target_size * ss
    img = Image.new("RGBA", (hi, hi), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    draw_mark_on_canvas(draw, hi, padding_units=0.8)
    return img.resize((target_size, target_size), Image.Resampling.LANCZOS)


def write_svg_and_vectors() -> None:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)

    # 1. Master standalone SVG logo (512x512 badge)
    svg_content = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="512" height="512">
  <rect x="0.8" y="0.8" width="22.4" height="22.4" rx="5.2" fill="#0A1628" stroke="#2D6CDF" stroke-width="0.65"/>
  <rect x="1.6" y="1.6" width="20.8" height="20.8" rx="4.5" fill="#18263E"/>
  <g transform="translate(2.5, 2.5) scale(0.79)">
    <rect x="2.2" y="4.4" width="15.4" height="11.2" rx="1.5" fill="#2D6CDF"/>
    <rect x="3.3" y="5.5" width="13.2" height="8.8" rx="0.8" fill="#10213B"/>
    <rect x="4.4" y="6.7" width="7.0" height="1.4" rx="0.45" fill="#66A3FF"/>
    <rect x="4.4" y="9.1" width="5.0" height="1.1" rx="0.4" fill="#4880D6" fill-opacity="0.85"/>
    <rect x="8.6" y="15.5" width="2.6" height="2.2" fill="#2D6CDF"/>
    <rect x="6.4" y="17.4" width="7.0" height="1.4" rx="0.65" fill="#66A3FF"/>
    <rect x="13.0" y="6.5" width="9.4" height="14.1" rx="2.1" fill="#0A1628"/>
    <rect x="13.8" y="7.3" width="7.8" height="12.5" rx="1.6" fill="#C9A84C"/>
    <rect x="14.7" y="8.2" width="6.0" height="10.7" rx="1.0" fill="#10213B"/>
    <circle cx="17.7" cy="9.1" r="0.45" fill="#E8C76B"/>
    <rect x="15.6" y="10.1" width="4.2" height="1.3" rx="0.45" fill="#E8C76B"/>
    <rect x="15.6" y="15.2" width="3.3" height="1.1" rx="0.4" fill="#66A3FF"/>
    <rect x="10.5" y="12.2" width="4.4" height="1.3" rx="0.5" fill="#E8ECF1"/>
    <polygon points="14.3,11.1 16.9,12.85 14.3,14.6" fill="#E8ECF1"/>
  </g>
</svg>
"""
    (ASSETS_DIR / "nashdesk_logo.svg").write_text(svg_content, encoding="utf-8")

    # 2. Android VectorDrawable for inline Overlay Pill & MainActivity header (24dp)
    drawable_dir = RES_DIR / "drawable"
    drawable_dir.mkdir(parents=True, exist_ok=True)
    mark_xml = """<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="24dp"
    android:height="24dp"
    android:viewportWidth="24"
    android:viewportHeight="24">
    <!-- Primary Desktop Display -->
    <path
        android:fillColor="#2D6CDF"
        android:pathData="M3.7,4.4 H16.1 A1.5,1.5 0 0 1 17.6,5.9 V14.1 A1.5,1.5 0 0 1 16.1,15.6 H3.7 A1.5,1.5 0 0 1 2.2,14.1 V5.9 A1.5,1.5 0 0 1 3.7,4.4 Z" />
    <path
        android:fillColor="#10213B"
        android:pathData="M4.1,5.5 H15.7 A0.8,0.8 0 0 1 16.5,6.3 V13.5 A0.8,0.8 0 0 1 15.7,14.3 H4.1 A0.8,0.8 0 0 1 3.3,13.5 V6.3 A0.8,0.8 0 0 1 4.1,5.5 Z" />
    <path
        android:fillColor="#66A3FF"
        android:pathData="M4.85,6.7 H10.95 A0.45,0.45 0 0 1 11.4,7.15 V7.65 A0.45,0.45 0 0 1 10.95,8.1 H4.85 A0.45,0.45 0 0 1 4.4,7.65 V7.15 A0.45,0.45 0 0 1 4.85,6.7 Z" />
    <path
        android:fillColor="#4880D6"
        android:pathData="M4.8,9.1 H9.0 A0.4,0.4 0 0 1 9.4,9.5 V9.8 A0.4,0.4 0 0 1 9.0,10.2 H4.8 A0.4,0.4 0 0 1 4.4,9.8 V9.5 A0.4,0.4 0 0 1 4.8,9.1 Z" />
    <path
        android:fillColor="#2D6CDF"
        android:pathData="M8.6,15.5 H11.2 V17.7 H8.6 Z" />
    <path
        android:fillColor="#66A3FF"
        android:pathData="M7.05,17.4 H12.75 A0.65,0.65 0 0 1 13.4,18.05 V18.15 A0.65,0.65 0 0 1 12.75,18.8 H7.05 A0.65,0.65 0 0 1 6.4,18.15 V18.05 A0.65,0.65 0 0 1 7.05,17.4 Z" />

    <!-- Smartphone cutout separator -->
    <path
        android:fillColor="#0A1628"
        android:pathData="M15.1,6.5 H20.3 A2.1,2.1 0 0 1 22.4,8.6 V18.5 A2.1,2.1 0 0 1 20.3,20.6 H15.1 A2.1,2.1 0 0 1 13.0,18.5 V8.6 A2.1,2.1 0 0 1 15.1,6.5 Z" />

    <!-- Extended Smartphone Display -->
    <path
        android:fillColor="#C9A84C"
        android:pathData="M15.4,7.3 H20.0 A1.6,1.6 0 0 1 21.6,8.9 V18.2 A1.6,1.6 0 0 1 20.0,19.8 H15.4 A1.6,1.6 0 0 1 13.8,18.2 V8.9 A1.6,1.6 0 0 1 15.4,7.3 Z" />
    <path
        android:fillColor="#10213B"
        android:pathData="M15.7,8.2 H19.7 A1.0,1.0 0 0 1 20.7,9.2 V17.9 A1.0,1.0 0 0 1 19.7,18.9 H15.7 A1.0,1.0 0 0 1 14.7,17.9 V9.2 A1.0,1.0 0 0 1 15.7,8.2 Z" />
    <path
        android:fillColor="#E8C76B"
        android:pathData="M17.7,8.65 A0.45,0.45 0 1,1 17.699,8.65 Z" />
    <path
        android:fillColor="#E8C76B"
        android:pathData="M16.05,10.1 H19.35 A0.45,0.45 0 0 1 19.8,10.55 V10.95 A0.45,0.45 0 0 1 19.35,11.4 H16.05 A0.45,0.45 0 0 1 15.6,10.95 V10.55 A0.45,0.45 0 0 1 16.05,10.1 Z" />
    <path
        android:fillColor="#66A3FF"
        android:pathData="M16.0,15.2 H18.5 A0.4,0.4 0 0 1 18.9,15.6 V15.9 A0.4,0.4 0 0 1 18.5,16.3 H16.0 A0.4,0.4 0 0 1 15.6,15.9 V15.6 A0.4,0.4 0 0 1 16.0,15.2 Z" />

    <!-- Extension Bridge Arrow -->
    <path
        android:fillColor="#E8ECF1"
        android:pathData="M11.0,12.2 H14.6 V11.1 L16.9,12.85 L14.6,14.6 V13.5 H11.0 A0.5,0.5 0 0 1 10.5,13.0 V12.7 A0.5,0.5 0 0 1 11.0,12.2 Z" />
</vector>
"""
    (drawable_dir / "ic_nashdesk_mark.xml").write_text(mark_xml, encoding="utf-8")

    # 3. Android Adaptive Icon layers (108dp safe canvas)
    bg_xml = """<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="108dp"
    android:height="108dp"
    android:viewportWidth="108"
    android:viewportHeight="108">
    <path android:fillColor="#0A1628" android:pathData="M0,0 H108 V108 H0 Z" />
    <path android:fillColor="#18263E" android:pathData="M10,10 H98 V98 H10 Z" />
</vector>
"""
    fg_xml = """<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="108dp"
    android:height="108dp"
    android:viewportWidth="108"
    android:viewportHeight="108">
    <group
        android:translateX="22.8"
        android:translateY="22.8"
        android:scaleX="2.6"
        android:scaleY="2.6">
        <path
            android:fillColor="#2D6CDF"
            android:pathData="M3.7,4.4 H16.1 A1.5,1.5 0 0 1 17.6,5.9 V14.1 A1.5,1.5 0 0 1 16.1,15.6 H3.7 A1.5,1.5 0 0 1 2.2,14.1 V5.9 A1.5,1.5 0 0 1 3.7,4.4 Z" />
        <path
            android:fillColor="#10213B"
            android:pathData="M4.1,5.5 H15.7 A0.8,0.8 0 0 1 16.5,6.3 V13.5 A0.8,0.8 0 0 1 15.7,14.3 H4.1 A0.8,0.8 0 0 1 3.3,13.5 V6.3 A0.8,0.8 0 0 1 4.1,5.5 Z" />
        <path
            android:fillColor="#66A3FF"
            android:pathData="M4.85,6.7 H10.95 A0.45,0.45 0 0 1 11.4,7.15 V7.65 A0.45,0.45 0 0 1 10.95,8.1 H4.85 A0.45,0.45 0 0 1 4.4,7.65 V7.15 A0.45,0.45 0 0 1 4.85,6.7 Z" />
        <path
            android:fillColor="#4880D6"
            android:pathData="M4.8,9.1 H9.0 A0.4,0.4 0 0 1 9.4,9.5 V9.8 A0.4,0.4 0 0 1 9.0,10.2 H4.8 A0.4,0.4 0 0 1 4.4,9.8 V9.5 A0.4,0.4 0 0 1 4.8,9.1 Z" />
        <path
            android:fillColor="#2D6CDF"
            android:pathData="M8.6,15.5 H11.2 V17.7 H8.6 Z" />
        <path
            android:fillColor="#66A3FF"
            android:pathData="M7.05,17.4 H12.75 A0.65,0.65 0 0 1 13.4,18.05 V18.15 A0.65,0.65 0 0 1 12.75,18.8 H7.05 A0.65,0.65 0 0 1 6.4,18.15 V18.05 A0.65,0.65 0 0 1 7.05,17.4 Z" />
        <path
            android:fillColor="#0A1628"
            android:pathData="M15.1,6.5 H20.3 A2.1,2.1 0 0 1 22.4,8.6 V18.5 A2.1,2.1 0 0 1 20.3,20.6 H15.1 A2.1,2.1 0 0 1 13.0,18.5 V8.6 A2.1,2.1 0 0 1 15.1,6.5 Z" />
        <path
            android:fillColor="#C9A84C"
            android:pathData="M15.4,7.3 H20.0 A1.6,1.6 0 0 1 21.6,8.9 V18.2 A1.6,1.6 0 0 1 20.0,19.8 H15.4 A1.6,1.6 0 0 1 13.8,18.2 V8.9 A1.6,1.6 0 0 1 15.4,7.3 Z" />
        <path
            android:fillColor="#10213B"
            android:pathData="M15.7,8.2 H19.7 A1.0,1.0 0 0 1 20.7,9.2 V17.9 A1.0,1.0 0 0 1 19.7,18.9 H15.7 A1.0,1.0 0 0 1 14.7,17.9 V9.2 A1.0,1.0 0 0 1 15.7,8.2 Z" />
        <path
            android:fillColor="#E8C76B"
            android:pathData="M17.7,8.65 A0.45,0.45 0 1,1 17.699,8.65 Z" />
        <path
            android:fillColor="#E8C76B"
            android:pathData="M16.05,10.1 H19.35 A0.45,0.45 0 0 1 19.8,10.55 V10.95 A0.45,0.45 0 0 1 19.35,11.4 H16.05 A0.45,0.45 0 0 1 15.6,10.95 V10.55 A0.45,0.45 0 0 1 16.05,10.1 Z" />
        <path
            android:fillColor="#66A3FF"
            android:pathData="M16.0,15.2 H18.5 A0.4,0.4 0 0 1 18.9,15.6 V15.9 A0.4,0.4 0 0 1 18.5,16.3 H16.0 A0.4,0.4 0 0 1 15.6,15.9 V15.6 A0.4,0.4 0 0 1 16.0,15.2 Z" />
        <path
            android:fillColor="#E8ECF1"
            android:pathData="M11.0,12.2 H14.6 V11.1 L16.9,12.85 L14.6,14.6 V13.5 H11.0 A0.5,0.5 0 0 1 10.5,13.0 V12.7 A0.5,0.5 0 0 1 11.0,12.2 Z" />
    </group>
</vector>
"""
    (drawable_dir / "ic_launcher_background.xml").write_text(bg_xml, encoding="utf-8")
    (drawable_dir / "ic_launcher_foreground.xml").write_text(fg_xml, encoding="utf-8")

    anydpi_dir = RES_DIR / "mipmap-anydpi-v26"
    anydpi_dir.mkdir(parents=True, exist_ok=True)
    adaptive_xml = """<?xml version="1.0" encoding="utf-8"?>
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@drawable/ic_launcher_background" />
    <foreground android:drawable="@drawable/ic_launcher_foreground" />
</adaptive-icon>
"""
    (anydpi_dir / "ic_launcher.xml").write_text(adaptive_xml, encoding="utf-8")
    (anydpi_dir / "ic_launcher_round.xml").write_text(adaptive_xml, encoding="utf-8")


def main() -> None:
    write_svg_and_vectors()

    # Master 512x512 logo PNG & multi-resolution Windows .ico
    logo_512 = render_app_icon(512, round_mask=False)
    logo_512.save(ASSETS_DIR / "nashdesk_logo_512.png", format="PNG")

    mark_256 = render_inline_mark(256)
    mark_256.save(ASSETS_DIR / "nashdesk_mark_256.png", format="PNG")

    ico_sizes = [(256, 256), (128, 128), (64, 64), (48, 48), (32, 32), (24, 24), (16, 16)]
    logo_512.save(ASSETS_DIR / "nashdesk.ico", format="ICO", sizes=ico_sizes)

    # Android mipmap fallback PNGs
    densities = {
        "mipmap-mdpi": 48,
        "mipmap-hdpi": 72,
        "mipmap-xhdpi": 96,
        "mipmap-xxhdpi": 144,
        "mipmap-xxxhdpi": 192,
    }
    for folder, px in densities.items():
        d = RES_DIR / folder
        d.mkdir(parents=True, exist_ok=True)
        render_app_icon(px, round_mask=False).save(d / "ic_launcher.png", format="PNG")
        render_app_icon(px, round_mask=True).save(d / "ic_launcher_round.png", format="PNG")

    print(f"Generated logo, .ico, SVG, and Android icons under {ASSETS_DIR} and {RES_DIR}")


if __name__ == "__main__":
    main()
