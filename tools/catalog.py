"""The default catalog of recitations, in the format the console reads
("quran-repo/1"), made from the catalogs of three providers.

    python3 tools/catalog.py OUT.json [--check]

The providers:
  mp3quran.net       its reciters and their moshafs (recitations)
  QuranicAudio       its qaris and the files each has, without the sections
                     of Haramain Taraweeh (yearly recordings of several
                     imams) and of recitations with a translation
  Islamic Network    its Arabic audio editions with one file per surah, at
                     128 kb/s, found by asking for surahs 1 and 114

Each entry of a provider becomes a recitation: a reciter, a riwaya (the
transmission recited), a style (murattal, mujawwad, muallim for teaching,
or other), the surahs it has, and the URL templates of its files ({sss}:
the surah number on three digits, {s}: without padding). A provider that
does not say the riwaya or the style leaves it to the others; alone, it
means Hafs, and murattal, or other when the name gives a recording (a year,
"older", "partial"...).

data/aliases.json alone says which entries of the providers are the same
recitation: they make one recitation, whose URLs are tried in the order
mp3quran, QuranicAudio, Islamic Network. Each alias gives:
  id                 the recitation's id
  reciter            the reciter's name in English, optional; it then names
  reciter_ar         (in Arabic, optional) all the recitations of the same
                     reciter at the same providers
  mp3quran           {"reciter": id, "moshaf": id}, or a list of them
  quranicaudio       a qari's id, or a list of them
  islamic_network    an edition's identifier, or a list of them
  note               for the reader of the table, not used here

The id of another recitation is made of the reciter's name, the riwaya and
the style, followed by the entry's variant (what its name adds, or its
folder) when the name gives the recording or an earlier recitation has the
same id. The recitations are in the order of the reciters' names, then
riwaya, then style, and the file is the same for the same answers of the
providers.

The surahs of a recitation are those its providers list: mp3quran answers
a surah a reciter lacks with another reciter's file, so asking its server
proves nothing. Islamic Network lists none and refuses a missing file: the
surahs of an edition no alias names are found by asking for each one.

--check asks each URL template for the first surah its provider has (a
HEAD request, or a GET of one byte when HEAD fails) and leaves out the
templates that fail, and the recitations left without one.
"""
import concurrent.futures
import http.client
import json
import os
import re
import sys
import threading
import unicodedata
import urllib.error
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ALIASES = os.path.join(ROOT, "data", "aliases.json")

FORMAT = "quran-repo/1"
CATALOG_NAME = "Quran default catalog"
SURAH_COUNT = 114
ID_MAX = 63
ID = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
USER_AGENT = "catalog.py"
TIMEOUT = 60
WORKERS = 16
REDIRECTS = 5

MP3QURAN_RECITERS = "https://www.mp3quran.net/api/v3/reciters?language=%s"
MP3QURAN_RIWAYAT = "https://www.mp3quran.net/api/v3/riwayat?language=eng"
MP3QURAN_MOSHAF = "https://www.mp3quran.net/api/v3/moshaf?language=eng"
QURANICAUDIO_QARIS = "https://quranicaudio.com/api/qaris"
QURANICAUDIO_FILES = "https://quranicaudio.com/api/qaris/%d/audio_files/mp3"
QURANICAUDIO_DOWNLOAD = "https://download.quranicaudio.com/quran/"
QURANICAUDIO_HAFS = 1   # the section of recitations, all in Hafs
QURANICAUDIO_OTHER = 3  # the section of the other riwayat
ISLAMIC_NETWORK_EDITIONS = "https://api.alquran.cloud/v1/edition?format=audio"
ISLAMIC_NETWORK_SURAH = "https://cdn.islamic.network/quran/audio-surah/128/%s/{s}.mp3"

# The order of the mirrors of a recitation.
PROVIDERS = ["mp3quran", "quranicaudio", "islamic_network"]

# Riwaya slugs by the way the providers write them, lowercase: the first
# pattern that matches wins, so a path (tariq) comes before its riwaya.
# mp3quran joins the article to some names ("Alazraq").
RIWAYAT = [
    (r"\bwarsh\b.*azraq\b", "warsh-azraq"),
    (r"\bwarsh\b.*asbahani\b", "warsh-asbahani"),
    (r"\bwarsh\b", "warsh"),
    (r"\bqal(?:on|oon|un)\b.*\bnasheet\b", "qalun-abu-nashit"),
    (r"\bqal(?:on|oon|un)\b", "qalun"),
    (r"\balbizi and qunbol\b", "bazzi-qunbul"),
    (r"\b(?:albizi|bazzi)\b", "bazzi"),
    (r"\bqunb[ou]l\b", "qunbul"),
    (r"\b(?:assosi|alsosi|soosi|susi)\b", "susi"),
    (r"\b(?:aldori|aldorai|doori|duri)\b.*\bkisa", "duri-kisai"),
    (r"\b(?:aldori|aldorai|doori|duri)\b", "duri-abu-amr"),
    (r"\b(?:abi al-haarith|abul-harith|abu al-harith)\b", "abu-al-harith"),
    (r"\bsh[ou]'?bah\b", "shuba"),
    (r"\bkhalaf\b", "khalaf"),
    (r"\b(?:rowis|ruways)\b", "ruways-rawh"),
    (r"\b(?:thakwan|dhakwan)\b", "ibn-dhakwan"),
    (r"\b(?:hesham|hisham)\b", "hisham"),
    (r"\bjammaz\b", "ibn-jammaz"),
    (r"\bhafs\b", "hafs"),
]
STYLES = [
    (r"\bmu[jg]awwa?d\b|\bmojawwad\b", "mujawwad"),
    (r"\bmu'?all[ai]m\b|\bmo'lim\b|\bchildren\b", "muallim"),
    (r"\bmurattal\b", "murattal"),
    (r"\btaraweeh\b|\bfeatured\b|\brecorded in\b", "other"),
]
# What a name may add to say which recording it is.
RECORDING = re.compile(r"\d{4}|\bpartial\b|\bolder\b|\bassorted\b|\bstudio\b")
# The parts of a name after the reciter's: [..], (..), and " - ..." at the end.
QUALIFIER = re.compile(r"\[([^\]]*)\]|\(([^)]*)\)|\s+-\s+(.*)$")
TRANSLATION = re.compile(r"translat|traduit", re.I)

warnings = []
# The connections of each thread, by host.
local = threading.local()


def warn(text):
    warnings.append(text)


def fetch_json(url):
    try:
        request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(request, timeout=TIMEOUT) as response:
            return json.loads(response.read())
    except (urllib.error.URLError, OSError, ValueError) as e:
        sys.exit("catalog: %s: %s" % (url, e))


def status(url, method="HEAD", headers=None):
    """The HTTP status of a request, redirects followed, 0 when it fails. The
    probes are thousands: each thread keeps a connection per host instead of
    opening one for each."""
    headers = dict(headers or {}, **{"User-Agent": USER_AGENT})
    connections = local.__dict__.setdefault("connections", {})
    for _ in range(REDIRECTS):
        parts = urllib.parse.urlsplit(url)
        if parts.scheme != "https":
            return 0
        for attempt in (1, 2):
            if parts.netloc not in connections:
                connections[parts.netloc] = http.client.HTTPSConnection(parts.netloc, timeout=TIMEOUT)
            connection = connections[parts.netloc]
            try:
                connection.request(method, parts.path + ("?" + parts.query if parts.query else ""), headers=headers)
                response = connection.getresponse()
                response.read()
                break
            except (http.client.HTTPException, OSError):
                connections.pop(parts.netloc).close()
                if attempt == 2:
                    return 0
        location = response.getheader("Location")
        if response.status not in (301, 302, 303, 307, 308) or not location:
            return response.status
        url = urllib.parse.urljoin(url, location)
    return 0


def reachable(url):
    """Whether the server has the file: HEAD, else a GET of its first byte."""
    return status(url) in (200, 206) or status(url, "GET", {"Range": "bytes=0-0"}) in (200, 206)


def parallel(function, items):
    """function applied to each item, several at a time; results in order."""
    with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
        return list(pool.map(function, items))


def match(table, text):
    text = text.lower()
    for pattern, value in table:
        if re.search(pattern, text):
            return value
    return None


def slug(text):
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode().lower()
    return re.sub(r"[^a-z0-9]+", "-", re.sub(r"['`]", "", text)).strip("-")


def clean(text):
    return re.sub(r"\s+", " ", (text or "").replace("`", "'")).strip()


def split_name(name):
    """The reciter's name, and what the provider adds to it."""
    qualifiers = [clean(next(g for g in m.groups() if g is not None)) for m in QUALIFIER.finditer(name)]
    return clean(QUALIFIER.sub("", name)), [q for q in qualifiers if q]


def classify(qualifiers, where):
    """The riwaya and the style the qualifiers of a name say (None for what
    they do not say), and whether they name a recording."""
    riwaya = style = None
    recording = False
    for q in qualifiers:
        r, s, rec = match(RIWAYAT, q), match(STYLES, q), bool(RECORDING.search(q.lower()))
        riwaya, style, recording = riwaya or r, style or s, recording or rec
        if not r and not s and not rec:
            warn("%s: %r names no riwaya, style or recording known here" % (where, q))
    return riwaya, style, recording


def entry(provider, key, order, names, kind, variant, surahs, url):
    """An entry of a provider. names: (English, Arabic); kind: (riwaya,
    style, whether the name gives the recording)."""
    return {"provider": provider, "key": key, "order": order, "reciter": names[0], "reciter_ar": names[1],
            "riwaya": kind[0], "style": kind[1], "recording": kind[2],
            "fallback": "other" if kind[2] else "murattal", "variant": variant, "surahs": surahs, "url": url}


def surah_numbers(values, where):
    numbers = set()
    for v in values:
        n = int(v) if str(v).strip().isdigit() else 0
        if 1 <= n <= SURAH_COUNT:
            numbers.add(n)
        else:
            warn("%s: surah %r left out" % (where, v))
    return frozenset(numbers)


def mp3quran_kinds():
    """The riwaya slug of each riwaya id and the style name of each moshaf
    type, from mp3quran's lists."""
    riwayat = {r["id"]: match(RIWAYAT, r["name"]) or r["name"]
               for r in fetch_json(MP3QURAN_RIWAYAT).get("riwayat", [])}
    styles = {m["id"]: m["name"].rsplit(" - ", 1)[-1] for m in fetch_json(MP3QURAN_MOSHAF).get("riwayat", [])}
    return riwayat, styles


def mp3quran():
    riwayat, styles = mp3quran_kinds()
    arabic = {r["id"]: r["name"] for r in fetch_json(MP3QURAN_RECITERS % "ar").get("reciters", [])}
    unknown = set()
    out = []
    for r in fetch_json(MP3QURAN_RECITERS % "eng").get("reciters", []):
        for m in r.get("moshaf", []):
            where = "mp3quran %s, moshaf %s" % (r["name"], m.get("id"))
            server = m.get("server") or ""
            if not re.match(r"^https://[\w.-]+/[\w./-]*/$", server):
                warn("%s: server %r left out" % (where, server))
                continue
            riwaya = riwayat.get(m.get("rewaya_id"), "riwaya %s" % m.get("rewaya_id"))
            if not ID.match(riwaya):
                unknown.add(riwaya)
                riwaya = slug(riwaya)
            style_name = styles.get(m.get("moshaf_type"), m.get("name", ""))
            style = match(STYLES, style_name)
            if not style:
                warn("%s: style %r read as other" % (where, style_name))
            out.append(entry("mp3quran", (r["id"], m["id"]), (r["id"], m["id"]),
                             (clean(r["name"]), clean(arabic.get(r["id"]))), (riwaya, style or "other", False),
                             server.rstrip("/").rsplit("/", 1)[-1],
                             surah_numbers((m.get("surah_list") or "").split(","), where), server + "{sss}.mp3"))
    for name in sorted(unknown):
        warn("mp3quran: riwaya %r has no slug here; written as %s" % (name, slug(name)))
    return out


def quranicaudio_surahs(qari):
    """The surahs of a qari: those with one file. A surah split into parts
    has no <sss>.mp3 file on the server."""
    files = fetch_json(QURANICAUDIO_FILES % qari)
    count = {}
    for f in files if isinstance(files, list) else []:
        n = f.get("surah_id")
        if isinstance(n, int) and 1 <= n <= SURAH_COUNT:
            count[n] = count.get(n, 0) + 1
    return frozenset(n for n, c in count.items() if c == 1)


def quranicaudio():
    qaris = [q for q in fetch_json(QURANICAUDIO_QARIS)
             if q.get("section_id") in (QURANICAUDIO_HAFS, QURANICAUDIO_OTHER)
             and re.match(r"^[\w.-]+(?:/[\w.-]+)*/$", q.get("relative_path") or "")]
    out = []
    for q, surahs in zip(qaris, parallel(lambda q: quranicaudio_surahs(q["id"]), qaris)):
        where = "QuranicAudio %d %s" % (q["id"], q["name"])
        name, qualifiers = split_name(q["name"])
        riwaya, style, recording = classify(qualifiers, where)
        if q["section_id"] == QURANICAUDIO_HAFS:
            riwaya = riwaya or "hafs"
        elif riwaya in (None, "hafs"):
            warn("%s: in the section of other riwayat, but names none" % where)
        if not surahs:
            warn("%s: no surah, left out" % where)
            continue
        out.append(entry("quranicaudio", q["id"], (0 if q.get("home") == 1 else 1, q["id"]),
                         (name, split_name(q.get("arabic_name") or "")[0]),
                         (riwaya, style, recording), " ".join(qualifiers) or "qa%d" % q["id"], surahs,
                         QURANICAUDIO_DOWNLOAD + q["relative_path"] + "{sss}.mp3"))
    return out


def islamic_network():
    """The Arabic editions with a file for surahs 1 and 114. Their other
    surahs are asked for later, for the editions no alias names."""
    editions = [e for e in fetch_json(ISLAMIC_NETWORK_EDITIONS).get("data", [])
                if e.get("language") == "ar" and re.match(r"^ar\.[a-z0-9-]+$", e.get("identifier", ""))
                and not TRANSLATION.search(e.get("englishName", "")) and e.get("englishName") != e["identifier"]]
    urls = [ISLAMIC_NETWORK_SURAH % e["identifier"] for e in editions]
    found = parallel(lambda u: reachable(u.format(s=1)) and reachable(u.format(s=SURAH_COUNT)), urls)
    out = []
    for e, url, ok in zip(editions, urls, found):
        if not ok:
            continue
        name, qualifiers = split_name(e["englishName"])
        riwaya, style, recording = classify(qualifiers, "Islamic Network %s" % e["identifier"])
        out.append(entry("islamic_network", e["identifier"], (e["identifier"],),
                         (name, split_name(e["name"])[0]), (riwaya, style, recording),
                         " ".join(qualifiers) or e["identifier"][3:], None, url))
    return out


def islamic_network_surahs(entries):
    """The entries with the surahs their server has."""
    probes = [(e, n) for e in entries for n in range(1, SURAH_COUNT + 1)]
    found = parallel(lambda p: reachable(p[0]["url"].format(s=p[1])), probes)
    have = {}
    for (e, n), ok in zip(probes, found):
        if ok:
            have.setdefault(e["key"], set()).add(n)
    return [dict(e, surahs=frozenset(have.get(e["key"], ()))) for e in entries]


def load_aliases():
    with open(ALIASES, encoding="utf-8") as f:
        aliases = json.load(f)["aliases"]
    ids = [a["id"] for a in aliases]
    for i in ids:
        if not ID.match(i) or len(i) > ID_MAX:
            sys.exit("catalog: aliases.json: bad id %r" % i)
    if len(set(ids)) != len(ids):
        sys.exit("catalog: aliases.json names an id twice")
    return aliases


def alias_keys(alias):
    """The (provider, key) of each entry an alias names, in mirror order."""
    keys = []
    for provider in PROVIDERS:
        values = alias.get(provider, [])
        for v in values if isinstance(values, list) else [values]:
            keys.append((provider, (v["reciter"], v["moshaf"]) if provider == "mp3quran" else v))
    return keys


def reciter_key(e):
    """Who the reciter is at the provider: its id at mp3quran, else its name."""
    return (e["provider"], e["key"][0] if e["provider"] == "mp3quran" else e["reciter"])


def kind(entries):
    """The riwaya and the style of entries of one recitation: each as the
    first entry that says it says, else Hafs and the first entry's default."""
    riwaya = next((e["riwaya"] for e in entries if e["riwaya"]), "hafs")
    style = next((e["style"] for e in entries if e["style"]), entries[0]["fallback"])
    return riwaya, style


def recitation(rid, reciter, reciter_ar, entries):
    """A recitation from entries of the same recitation, in mirror order.
    An entry that says another riwaya or style is left out."""
    riwaya, style = kind(entries)
    kept = []
    for e in entries:
        if e["riwaya"] not in (None, riwaya) or e["style"] not in (None, style):
            warn("%s: %s %s says %s %s; left out" % (rid, e["provider"], e["key"], e["riwaya"], e["style"]))
        else:
            kept.append(e)
    surahs = frozenset().union(*[e["surahs"] for e in kept if e["surahs"] is not None])
    # Each mirror with the first surah its provider has, for --check.
    mirrors = [(e["url"], e["provider"], min(e["surahs"] or surahs, default=1)) for e in kept]
    return {"id": rid, "reciter": reciter, "reciter_ar": reciter_ar, "riwaya": riwaya, "style": style,
            "surahs": surahs, "mirrors": mirrors}


def apply_aliases(entries, aliases):
    """The recitations of the aliases, the entries no alias names, and the
    names the aliases give each reciter."""
    by_key = {(e["provider"], e["key"]): e for e in entries}
    used = set()
    names = {}
    out = []
    for alias in aliases:
        found = []
        for key in alias_keys(alias):
            if key in used:
                sys.exit("catalog: aliases.json: %s %s is in two aliases" % key)
            if key not in by_key:
                warn("alias %s: %s %s not found" % (alias["id"], key[0], key[1]))
                continue
            used.add(key)
            found.append(by_key[key])
        if not found:
            continue
        reciter = alias.get("reciter") or found[0]["reciter"]
        reciter_ar = alias.get("reciter_ar") or next((e["reciter_ar"] for e in found if e["reciter_ar"]), "")
        out.append(recitation(alias["id"], reciter, reciter_ar, found))
        if "reciter" in alias:
            for e in found:
                if names.setdefault(reciter_key(e), (reciter, reciter_ar)) != (reciter, reciter_ar):
                    warn("alias %s: %s %s is already named %s / %s" % (alias["id"], e["provider"], e["key"],
                                                                       *names[reciter_key(e)]))
    rest = [e for e in entries if (e["provider"], e["key"]) not in used]
    return out, rest, names


def make_id(name, riwaya, style, variant=None):
    tail = "-".join(s for s in (riwaya, style, slug(variant) if variant else "") if s)
    return (slug(name)[:ID_MAX - len(tail) - 1].strip("-") + "-" + tail)[:ID_MAX].strip("-")


def own_recitations(entries, names, taken):
    """A recitation for each entry no alias names. Its id adds its variant
    when its name gives the recording, or when an earlier recitation (from
    mp3quran first, then from a provider's main entry) has the same."""
    out = []
    for e in sorted(entries, key=lambda e: (PROVIDERS.index(e["provider"]), e["order"])):
        reciter, reciter_ar = names.get(reciter_key(e), (e["reciter"], e["reciter_ar"]))
        riwaya, style = kind([e])
        rid = make_id(reciter, riwaya, style, e["variant"] if e["recording"] else None)
        n = 1
        while rid in taken:
            rid = make_id(reciter, riwaya, style, e["variant"] + ("" if n == 1 else " %d" % n))
            n += 1
        taken.add(rid)
        out.append(recitation(rid, reciter, reciter_ar, [e]))
    return out


def ranges(numbers):
    """1,2,3,5 as "1-3,5"."""
    parts = []
    for n in sorted(numbers):
        if parts and parts[-1][1] == n - 1:
            parts[-1][1] = n
        else:
            parts.append([n, n])
    return ",".join(str(a) if a == b else "%d-%d" % (a, b) for a, b in parts)


def check(recitations):
    """The recitations without the URL templates whose first surah does not
    answer, and without those left with none."""
    probes = [(r["id"], m) for r in recitations for m in r["mirrors"]]
    ok = parallel(lambda p: reachable(p[1][0].format(s=p[1][2], sss="%03d" % p[1][2])), probes)
    failed = {(rid, m[0]) for (rid, m), good in zip(probes, ok) if not good}
    out = []
    for r in recitations:
        for url, _, first in r["mirrors"]:
            if (r["id"], url) in failed:
                print("check: %s: %s does not answer for surah %d, left out" % (r["id"], url, first))
        kept = [m for m in r["mirrors"] if (r["id"], m[0]) not in failed]
        if kept:
            out.append(dict(r, mirrors=kept))
        else:
            print("check: %s has no URL left, left out" % r["id"])
    return out


def write(path, recitations):
    keys = ("id", "reciter", "reciter_ar", "riwaya", "style", "surahs", "urls")
    fields = [dict(r, surahs=ranges(r["surahs"]), urls=[m[0] for m in r["mirrors"]]) for r in recitations]
    lines = [json.dumps({k: f[k] for k in keys}, ensure_ascii=False, separators=(",", ":")) for f in fields]
    head = json.dumps({"format": FORMAT, "name": CATALOG_NAME}, separators=(",", ":"))[:-1]
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(head + ',"recitations":[\n' + ",\n".join(lines) + "\n]}\n")


def report(read, recitations):
    for provider in PROVIDERS:
        used = sum(1 for r in recitations for m in r["mirrors"] if m[1] == provider)
        print("%-16s %4d entries read, %4d URLs in the catalog" % (provider, read[provider], used))
    mirrored = sum(1 for r in recitations if len(r["mirrors"]) > 1)
    print("%d recitations, %d of them with 2 URLs or more" % (len(recitations), mirrored))
    for w in warnings:
        print("warning: " + w, file=sys.stderr)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    args = sys.argv[1:]
    if not args or args[0].startswith("-") or args[1:] not in ([], ["--check"]):
        sys.exit(__doc__)
    aliases = load_aliases()
    entries = mp3quran() + quranicaudio() + islamic_network()
    read = {p: sum(1 for e in entries if e["provider"] == p) for p in PROVIDERS}
    aliased, rest, names = apply_aliases(entries, aliases)
    rest = ([e for e in rest if e["provider"] != "islamic_network"]
            + islamic_network_surahs([e for e in rest if e["provider"] == "islamic_network"]))
    recitations = aliased + own_recitations(rest, names, {r["id"] for r in aliased})
    for r in recitations:
        if not r["surahs"]:
            warn("%s: no surah known, left out" % r["id"])
    recitations = [r for r in recitations if r["surahs"]]
    if args[1:]:
        recitations = check(recitations)
    recitations.sort(key=lambda r: (r["reciter"].casefold(), r["riwaya"], r["style"], r["id"]))
    write(args[0], recitations)
    report(read, recitations)


if __name__ == "__main__":
    main()
