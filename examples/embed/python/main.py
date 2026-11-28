"""Ooidget from Python (ctypes, nothing to build): load the toggle, label it, lay it out, click it.

    python main.py [path\to\ooidget_c.dll] [path\to\toggle.json]
"""
import ctypes, pathlib, sys

here = pathlib.Path(__file__).parent
lib = ctypes.CDLL(sys.argv[1] if len(sys.argv) > 1 else "ooidget_c")
c, P = ctypes.c_char_p, ctypes.c_void_p
for name, args, res in [
    ("oo_document_new", [c], P), ("oo_document_free", [P], None), ("oo_last_error", [], c),
    ("oo_widget_new", [P, c], P), ("oo_widget_free", [P], None), ("oo_widget_patch", [P, c], None),
    ("oo_widget_get", [P, ctypes.c_int], c),
    ("oo_widget_frame", [P, ctypes.c_float, ctypes.c_float, ctypes.c_float, ctypes.c_float, ctypes.c_double], c),
    ("oo_widget_pointer", [P, ctypes.c_int, ctypes.c_float, ctypes.c_float, ctypes.c_double], ctypes.c_int),
]:
    f = getattr(lib, name); f.argtypes = args; f.restype = res

MOVE, DOWN, UP, STATE = 0, 1, 2, 0
doc = lib.oo_document_new(pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else here.parent / "toggle.json").read_bytes())
if not doc:
    sys.exit(f"toggle.json did not load: {lib.oo_last_error().decode()}")
w = lib.oo_widget_new(doc, b"toggle")
lib.oo_widget_patch(w, b'{"label": "Loop"}')
print("state:", lib.oo_widget_get(w, STATE).decode())
print("frame:", len(lib.oo_widget_frame(w, 96, 32, 1, 1, 0)), "bytes")
lib.oo_widget_pointer(w, MOVE, 48, 16, 0)
lib.oo_widget_pointer(w, DOWN, 48, 16, 10)
print("click:", lib.oo_widget_pointer(w, UP, 48, 16, 20))
print("state:", lib.oo_widget_get(w, STATE).decode())
lib.oo_widget_free(w)
lib.oo_document_free(doc)
