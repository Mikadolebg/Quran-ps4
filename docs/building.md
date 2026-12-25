# Building

`build/build.sh` on Linux, or `build\build.bat` on Windows (it goes through
WSL). The package ends up in `out/`.

The first build downloads the OpenOrbis toolchain, Mbed TLS and the root
certificates. Their versions and checksums are in `build/pins.env`.

| | |
|---|---|
| `build.sh test` | Run the tests on your computer |
| `build.sh render` | Draw every screen of the app into `out/renders/` |
| `build.sh fuzz [seconds]` | Fuzz the audio readers and the JSON parser |
| `build.sh save-toolchain` | Keep the toolchain in `build/toolchain/` (5 GB) to build offline |

`render` needs the console's fonts, which I can't include. Copy the ones
listed in `tools/render/render.c` from `/preinst/common/font/` to
`build/fonts/`.

## The code

- `app/`: what you see on the TV
- `daemon/`: the service. It plays, downloads and serves the remote control
  page, and stays alive when the app is closed
- `web/`: that page
- `common/`: what the app and the service share
- `data/`: the recitations, put together by `tools/catalog.py`

Both programs log to `/user/home/quran/quran.log`.

## Translating

Texts are in `i18n/`, one file per language. Copy `en.json`, translate the
values, and add your language to `i18n/languages.json`.

Keep `%d`, `%s` and `%zu` in the same order as in English. Keys ending in
`_one` are for a count of 1; leave them out if your language doesn't need
them. `python3 tools/i18n.py check` tells you what's missing.
