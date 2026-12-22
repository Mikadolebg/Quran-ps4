"""The 114 surahs, as the table of common/surah.h.

    python3 tools/surahs.py OUT.c

Names, meanings, ayah counts and places of revelation come from Quran.com's
API. The ayah counts and the places are checked against Tanzil's metadata,
and the script stops on any difference between the two, or when the totals
are not 6236 ayahs, 86 Meccan and 28 Medinan surahs. The file written is
ASCII: other characters are \\x escapes of their UTF-8 bytes.
"""
import json
import re
import string
import sys
import urllib.request

QURAN_COM = "https://api.quran.com/api/v4/chapters?language=en"
TANZIL = "https://tanzil.net/res/text/metadata/quran-data.js"
# api.quran.com refuses Python's default User-Agent.
USER_AGENT = "surahs.py"

SURAH_COUNT = 114
AYAH_TOTAL = 6236
MEDINAN_TOTAL = 28

# A surah of Tanzil's QuranData.Sura: [start, ayas, order, rukus, name,
# tname, ename, type].
TANZIL_SURAH = re.compile(r"^\s*\[\d+, (\d+), \d+, \d+, .*'(Meccan|Medinan)'\],?$", re.M)


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.read().decode("utf-8")


def text_field(value, what):
    if not isinstance(value, str) or not value.strip():
        sys.exit("surahs: Quran.com gives no %s" % what)
    return value.strip()


def quran_com():
    """The surahs in order, from Quran.com: dicts of ayahs, medinan,
    name_ar, name and meaning."""
    chapters = json.loads(fetch(QURAN_COM)).get("chapters")
    if not isinstance(chapters, list) or len(chapters) != SURAH_COUNT:
        sys.exit("surahs: Quran.com does not list %d chapters" % SURAH_COUNT)
    surahs = []
    for number, chapter in enumerate(chapters, 1):
        if chapter.get("id") != number:
            sys.exit("surahs: Quran.com's chapter %d has the id %r" % (number, chapter.get("id")))
        ayahs = chapter.get("verses_count")
        place = chapter.get("revelation_place")
        if not isinstance(ayahs, int) or ayahs <= 0:
            sys.exit("surahs: Quran.com gives surah %d %r ayahs" % (number, ayahs))
        if place not in ("makkah", "madinah"):
            sys.exit("surahs: Quran.com gives surah %d the place %r" % (number, place))
        surahs.append({
            "ayahs": ayahs,
            "medinan": place == "madinah",
            "name_ar": text_field(chapter.get("name_arabic"), "Arabic name for surah %d" % number),
            "name": text_field(chapter.get("name_simple"), "name for surah %d" % number),
            "meaning": text_field((chapter.get("translated_name") or {}).get("name"),
                                  "meaning for surah %d" % number),
        })
    return surahs


def tanzil():
    """The surahs in order, from Tanzil: (ayahs, medinan) pairs."""
    script = fetch(TANZIL)
    start = script.find("QuranData.Sura = [")
    end = script.find("];", start)
    if start < 0 or end < 0:
        sys.exit("surahs: Tanzil's metadata has no QuranData.Sura")
    rows = TANZIL_SURAH.findall(script[start:end])
    if len(rows) != SURAH_COUNT:
        sys.exit("surahs: Tanzil's QuranData.Sura has %d surahs" % len(rows))
    return [(int(ayahs), kind == "Medinan") for ayahs, kind in rows]


def check(surahs, reference):
    """Stops on a difference between the two sources, or on totals other
    than the known ones."""
    problems = []
    for number, (surah, (ayahs, medinan)) in enumerate(zip(surahs, reference), 1):
        if surah["ayahs"] != ayahs:
            problems.append("surah %d: %d ayahs at Quran.com, %d at Tanzil" % (number, surah["ayahs"], ayahs))
        if surah["medinan"] != medinan:
            problems.append("surah %d: %s at Quran.com, %s at Tanzil" % (
                number, "Medinan" if surah["medinan"] else "Meccan", "Medinan" if medinan else "Meccan"))
    ayah_total = sum(s["ayahs"] for s in surahs)
    medinan_total = sum(1 for s in surahs if s["medinan"])
    if ayah_total != AYAH_TOTAL:
        problems.append("%d ayahs in all instead of %d" % (ayah_total, AYAH_TOTAL))
    if medinan_total != MEDINAN_TOTAL:
        problems.append("%d Medinan surahs instead of %d" % (medinan_total, MEDINAN_TOTAL))
    if problems:
        sys.exit("surahs: the sources disagree:\n  " + "\n  ".join(problems))


def c_string(text):
    """text as an ASCII C string literal. A \\x escape reads every hex digit
    after it, so a literal followed by one is closed and opened again."""
    out = []
    after_hex = False
    for ch in text:
        if ord(ch) > 0x7e:
            out += ["\\x%02x" % b for b in ch.encode("utf-8")]
            after_hex = True
            continue
        if after_hex and ch in string.hexdigits:
            out.append('" "')
        if ch in "\\\"?":
            out.append("\\" + ch)
        elif ord(ch) < 0x20:
            out.append("\\%03o" % ord(ch))
        else:
            out.append(ch)
        after_hex = False
    return '"' + "".join(out) + '"'


def write_c(path, surahs):
    lines = ["/* Generated by tools/surahs.py from Quran.com, checked against Tanzil. */",
             '#include "surah.h"', "",
             "const struct surah surahs[SURAH_COUNT + 1] = {",
             '    {0, 0, "", "", ""},']
    for s in surahs:
        lines.append("    {%d, %d, %s, %s, %s}," % (s["ayahs"], 1 if s["medinan"] else 0, c_string(s["name_ar"]),
                                                    c_string(s["name"]), c_string(s["meaning"])))
    lines.append("};")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    surahs = quran_com()
    check(surahs, tanzil())
    write_c(sys.argv[1], surahs)


if __name__ == "__main__":
    main()
