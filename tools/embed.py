"""Writes a C file holding a file's bytes, NUL ended, as `const char NAME[]`
and its length as `const size_t NAME_size`.

    python3 tools/embed.py IN OUT.c NAME

The service carries Mozilla's roots (daemon/main.c) and the remote control
page (daemon/web.c) this way.
"""
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: embed.py IN OUT.c NAME")
    path, out, name = sys.argv[1:]
    with open(path, "rb") as f:
        data = f.read()
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
    with open(out, "w", newline="\n") as f:
        f.write("/* Generated from %s by tools/embed.py. */\n" % path.rsplit("/", 1)[-1])
        f.write("#include <stddef.h>\n\n")
        f.write("const char %s[] = {\n%s\n    0};\n" % (name, "\n".join(lines)))
        f.write("const size_t %s_size = %d;\n" % (name, len(data)))


if __name__ == "__main__":
    main()
