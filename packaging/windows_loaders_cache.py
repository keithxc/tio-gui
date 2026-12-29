"""Generate relocatable gdk-pixbuf loaders.cache.in for Windows bundles."""
from pathlib import Path

# Upstream gdk-pixbuf 2.x + librsvg loader metadata keyed by DLL filename stem.
_STANZAS = {
    "libpixbufloader-ani": (
        '"ani" 4 "gdk-pixbuf" "Windows animated cursor" "LGPL"\n'
        '"application/x-navi-animation" ""\n'
        '"ani" ""\n'
        '"RIFF    ACON" "    xxxx    " 100\n'
    ),
    "libpixbufloader-bmp": (
        '"bmp" 5 "gdk-pixbuf" "BMP" "LGPL"\n'
        '"image/bmp" "image/x-bmp" "image/x-MS-bmp" ""\n'
        '"bmp" ""\n'
        '"BM" "" 100\n'
    ),
    "libpixbufloader-gif": (
        '"gif" 4 "gdk-pixbuf" "GIF" "LGPL"\n'
        '"image/gif" ""\n'
        '"gif" ""\n'
        '"GIF8" "" 100\n'
    ),
    "libpixbufloader-icns": (
        '"icns" 4 "gdk-pixbuf" "MacOS X icon" "GPL"\n'
        '"image/x-icns" ""\n'
        '"icns" ""\n'
        '"icns" "" 100\n'
    ),
    "libpixbufloader-ico": (
        '"ico" 5 "gdk-pixbuf" "Windows icon" "LGPL"\n'
        '"image/x-icon" "image/x-ico" "image/x-win-bitmap" "image/vnd.microsoft.icon" '
        '"application/ico" "image/ico" "image/icon" "text/ico" ""\n'
        '"ico" "cur" ""\n'
        '"  \\001   " "zz znz" 100\n'
        '"  \\002   " "zz znz" 100\n'
    ),
    "libpixbufloader-jpeg": (
        '"jpeg" 5 "gdk-pixbuf" "JPEG" "LGPL"\n'
        '"image/jpeg" ""\n'
        '"jpeg" "jpe" "jpg" ""\n'
        '"\\377\\330" "" 100\n'
    ),
    "libpixbufloader-png": (
        '"png" 5 "gdk-pixbuf" "PNG" "LGPL"\n'
        '"image/png" ""\n'
        '"png" ""\n'
        '"\\211PNG\\r\\n\\032\\n" "" 100\n'
    ),
    "libpixbufloader-pnm": (
        '"pnm" 4 "gdk-pixbuf" "PNM/PBM/PGM/PPM" "LGPL"\n'
        '"image/x-portable-anymap" "image/x-portable-bitmap" '
        '"image/x-portable-graymap" "image/x-portable-pixmap" ""\n'
        '"pnm" "pbm" "pgm" "ppm" ""\n'
        '"P1" "" 100\n"P2" "" 100\n"P3" "" 100\n"P4" "" 100\n"P5" "" 100\n"P6" "" 100\n'
    ),
    "libpixbufloader-qtif": (
        '"qtif" 4 "gdk-pixbuf" "QuickTime" "LGPL"\n'
        '"image/x-quicktime" "image/qtif" ""\n'
        '"qtif" "qif" ""\n'
        '"abcdidsc" "xxxx    " 100\n'
        '"abcdidat" "xxxx    " 100\n'
    ),
    "libpixbufloader-tga": (
        '"tga" 4 "gdk-pixbuf" "Targa" "LGPL"\n'
        '"image/x-tga" ""\n'
        '"tga" "targa" ""\n'
        '" \\001\\001" "x  " 100\n" \\001\\t" "x  " 100\n'
        '"  \\002" "xz " 99\n"  \\003" "xz " 100\n'
        '"  \\n" "xz " 100\n"  \\v" "xz " 100\n'
    ),
    "libpixbufloader-tiff": (
        '"tiff" 5 "gdk-pixbuf" "TIFF" "LGPL"\n'
        '"image/tiff" ""\n'
        '"tiff" "tif" ""\n'
        '"MM *" "  z " 100\n"II* " "   z" 100\n'
        '"II* \\020   CR\\002 " "   z zzz   z" 0\n'
    ),
    "libpixbufloader-xbm": (
        '"xbm" 4 "gdk-pixbuf" "XBM" "LGPL"\n'
        '"image/x-xbitmap" ""\n'
        '"xbm" ""\n'
        '"#define " "" 100\n"/*" "" 50\n'
    ),
    "libpixbufloader-xpm": (
        '"legacy-xpm" 4 "gdk-pixbuf" "XPM" "LGPL"\n'
        '"image/x-xpixmap" ""\n'
        '""\n'
        '"/* XPM */" "" 100\n'
    ),
    "pixbufloader_svg": (
        '"svg" 6 "gdk-pixbuf" "Scalable Vector Graphics" "LGPL"\n'
        '"image/svg+xml" "image/svg" "image/svg-xml" "image/vnd.adobe.svg+xml" '
        '"text/xml-svg" "image/svg+xml-compressed" ""\n'
        '"svg" "svgz" "svg.gz" ""\n'
        '" <svg" "*    " 100\n'
        '" <!DOCTYPE svg" "*             " 100\n'
    ),
}
_STANZAS["libpixbufloader-svg"] = _STANZAS["pixbufloader_svg"]


def write_windows_loaders_cache(stage: Path) -> Path:
    """Write stage/loaders.cache.in referencing @BUNDLE_RESOURCES@ with POSIX slashes."""
    loaders_dir = stage / "lib/gdk-pixbuf-2.0/2.10.0/loaders"
    lines = [
        "# GdkPixbuf Image Loader Modules file\n",
        "# Pre-generated at packaging time to avoid spawning gdk-pixbuf-query-loaders.exe at launch.\n\n",
    ]
    for dll in sorted(loaders_dir.glob("*.dll")):
        stanza = _STANZAS.get(dll.stem.lower())
        if not stanza:
            continue
        rel = dll.relative_to(stage).as_posix()
        lines.append(f'"@BUNDLE_RESOURCES@/{rel}"\n{stanza}\n')
    target = stage / "loaders.cache.in"
    target.write_text("".join(lines), encoding="utf-8")
    return target
