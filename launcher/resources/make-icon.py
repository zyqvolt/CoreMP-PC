from ctypes import CDLL, POINTER, Structure, byref, c_char, c_char_p, c_int, c_uint32, c_void_p, c_ubyte
from math import floor
from os import fsencode
from pathlib import Path
from struct import pack
from sys import argv


class Image(Structure):
    _fields_ = [("opaque", c_void_p), ("version", c_uint32), ("width", c_uint32),
                ("height", c_uint32), ("format", c_uint32), ("flags", c_uint32),
                ("colormap", c_uint32), ("error", c_uint32), ("message", c_char * 64)]


def read_png(path):
    png = CDLL("libpng16.so.16")
    begin = png.png_image_begin_read_from_file
    begin.argtypes = (POINTER(Image), c_char_p)
    finish = png.png_image_finish_read
    finish.argtypes = (POINTER(Image), c_void_p, c_void_p, c_int, c_void_p)
    free = png.png_image_free
    free.argtypes = (POINTER(Image),)
    free.restype = None
    image = Image(version=1, format=3)
    try:
        if not begin(byref(image), fsencode(path)):
            raise SystemExit(image.message.decode())
        if image.width != image.height or image.width > 2048:
            raise SystemExit("Use a square logo PNG up to 2048 pixels")
        image.format = 3
        pixels = (c_ubyte * (image.width * image.height * 4))()
        if not finish(byref(image), None, pixels, 0, None):
            raise SystemExit(image.message.decode())
        return pixels, image.width
    finally:
        free(byref(image))


def sample_axis(width, size):
    axis = []
    for pixel in range(size):
        position = max(0, min(width - 1, (pixel + 0.5) * width / size - 0.5))
        first = floor(position)
        axis.append((first, min(first + 1, width - 1), position - first))
    return axis


def frame(pixels, width, size):
    axis = sample_axis(width, size)
    bitmap, mask = bytearray(), bytearray()
    for y1, y2, wy in reversed(axis):
        scan = bytearray(((size + 31) // 32) * 4)
        for x, (x1, x2, wx) in enumerate(axis):
            offsets = ((y1 * width + x1) * 4, (y1 * width + x2) * 4,
                       (y2 * width + x1) * 4, (y2 * width + x2) * 4)
            weights = ((1 - wy) * (1 - wx), (1 - wy) * wx, wy * (1 - wx), wy * wx)
            opacity = [pixels[offset + 3] * weight for offset, weight in zip(offsets, weights)]
            alpha = sum(opacity)
            if round(alpha):
                bitmap.extend(round(sum(pixels[offset + c] * a for offset, a in zip(offsets, opacity)) / alpha)
                              for c in (2, 1, 0))
                bitmap.append(round(alpha))
            else:
                bitmap.extend(b"\0\0\0\0")
                scan[x // 8] |= 0x80 >> (x % 8)
        mask.extend(scan)
    header = pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, len(bitmap), 0, 0, 0, 0)
    return header + bitmap + mask


def placeholder(font_path, target):
    from ctypes import c_double, c_long
    from math import pi

    cairo, freetype = CDLL("libcairo.so.2"), CDLL("libfreetype.so.6")

    class Extents(Structure):
        _fields_ = [(name, c_double) for name in
                    ("x_bearing", "y_bearing", "width", "height", "x_advance", "y_advance")]

    def call(library, name, output, *inputs):
        method = getattr(library, name)
        method.restype = output
        method.argtypes = inputs
        return method

    library, face = c_void_p(), c_void_p()
    init = call(freetype, "FT_Init_FreeType", c_int, POINTER(c_void_p))
    new_face = call(freetype, "FT_New_Face", c_int, c_void_p, c_char_p, c_long, POINTER(c_void_p))
    if init(byref(library)) or new_face(library, fsencode(font_path), 0, byref(face)):
        raise SystemExit(f"Could not load rounded font {font_path}")
    size = 256
    surface = call(cairo, "cairo_image_surface_create", c_void_p, c_int, c_int, c_int)(0, size, size)
    context = call(cairo, "cairo_create", c_void_p, c_void_p)(surface)
    font = call(cairo, "cairo_ft_font_face_create_for_ft_face", c_void_p, c_void_p, c_int)(face, 0)

    arc = call(cairo, "cairo_arc", None, c_void_p, c_double, c_double, c_double, c_double, c_double)
    for x, y, start in ((198, 58, -pi / 2), (198, 198, 0), (58, 198, pi / 2), (58, 58, pi)):
        arc(context, x, y, 46, start, start + pi / 2)
    call(cairo, "cairo_close_path", None, c_void_p)(context)
    rgb = call(cairo, "cairo_set_source_rgb", None, c_void_p, c_double, c_double, c_double)
    rgb(context, 242 / 255, 140 / 255, 24 / 255)
    call(cairo, "cairo_fill", None, c_void_p)(context)
    call(cairo, "cairo_set_font_face", None, c_void_p, c_void_p)(context, font)
    call(cairo, "cairo_set_font_size", None, c_void_p, c_double)(context, 179)
    extents = Extents()
    call(cairo, "cairo_text_extents", None, c_void_p, c_char_p, POINTER(Extents))(context, b"C", byref(extents))
    x = (size - extents.width) / 2 - extents.x_bearing
    y = (size - extents.height) / 2 - extents.y_bearing
    call(cairo, "cairo_move_to", None, c_void_p, c_double, c_double)(context, x, y)
    rgb(context, 1, 1, 1)
    call(cairo, "cairo_show_text", None, c_void_p, c_char_p)(context, b"C")
    result = call(cairo, "cairo_surface_write_to_png", c_int, c_void_p, c_char_p)(surface, fsencode(target))
    for name, handle in (("cairo_font_face_destroy", font), ("cairo_destroy", context),
                         ("cairo_surface_destroy", surface)):
        call(cairo, name, None, c_void_p)(handle)
    call(freetype, "FT_Done_Face", c_int, c_void_p)(face)
    call(freetype, "FT_Done_FreeType", c_int, c_void_p)(library)
    if result:
        raise SystemExit(f"Could not write {target}")


if len(argv) == 5 and argv[1] == "--placeholder":
    _, _, font, source, target = argv
    placeholder(font, source)
else:
    source, target = argv[1:]
pixels, width = read_png(source)
sizes = (16, 24, 32, 48, 64, 128, 256)
directory = bytearray(pack("<HHH", 0, 1, len(sizes)))
offset = len(directory) + len(sizes) * 16
frames = bytearray()
for size in sizes:
    data = frame(pixels, width, size)
    directory.extend(pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
    frames.extend(data)
    offset += len(data)
Path(target).write_bytes(directory + frames)
