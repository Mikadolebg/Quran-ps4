# Quran-ps4

A PS4 homebrew to listen to the Quran: 389 recitations from mp3quran.net,
QuranicAudio and Islamic Network, streamed, or downloaded to listen
without a connection. The recitation goes on when the app is closed and
while a game runs, and shows in the quick menu like the system's own
players.

![The list of surahs, a surah playing while it downloads](docs/screenshots/surahs.png)

## Features

- 389 recitations in 19 readings (riwayat): Hafs, Warsh, Qalun, Ad-Duri
  and others, murattal, mujawwad and teaching recitations
- Streaming, which keeps nothing on the console. A recitation found at
  several sources goes on from the next one when a source fails
- Downloads of a surah or of a whole recitation, which play while they
  download and then without a connection; a ring shows their progress
- Favourites, sorted by surah, by reciter or newest first, showing all of
  them, only those downloaded or only the others; favourite reciters at
  the top of the reciters' list; the classic reciters are there from the
  start, each of them can be taken out
- Recent: the 20 surahs played last, each recitation once, the latest
  first, with where each one goes on from; a line sets the five latest
  apart
- Several rows selected at once, to add or remove favourites, download,
  cancel or delete them together; a deletion, and a change of many
  favourites at once, is asked first
- Search: a surah by its number, its name in Latin letters however it is
  spelt, its Arabic name or its meaning; a reciter by name
- Each surah of each reciter starts again where it was left
- Play, pause, previous and next from the quick menu (hold the PS button),
  with the surah and the reciter
- A remote control page for a phone or a computer on the same network,
  which can also browse the lists, play, download and set favourites; an
  Android app, [Quran Companion](https://github.com/Mikadolebg/Quran-ps4-companion),
  finds the console and opens it
- Repositories: the list of recitations is a JSON file that the app
  fetches again once a day, and more repositories can be added
- Four themes: Night, Daylight (the colours of mp3quran.net's phone app),
  Emerald and Sand
- 15 languages: English, French, German, Dutch, Spanish, Italian,
  Portuguese, Polish, Turkish, Russian, Simplified and Traditional Chinese,
  Japanese, Korean and Arabic

<p>
  <img src="docs/screenshots/reciters.png" alt="The favourite reciters above every reciter" width="49%">
  <img src="docs/screenshots/recent.png" alt="The surahs played lately, with where each one goes on from" width="49%">
</p>
<p>
  <img src="docs/screenshots/selection.png" alt="Several surahs selected, and what can be done with them" width="49%">
  <img src="docs/screenshots/daylight.png" alt="The Daylight theme" width="49%">
</p>

## Requirements

A jailbroken PS4 with GoldHEN, connected to the Internet for the surahs not
downloaded. Written for firmware 10.50.

## Installation

1. Download the package from the
   [latest release](https://github.com/Mikadolebg/Quran-ps4/releases/latest)
   and install it with GoldHEN's Package Installer.
2. Launch Quran. After each install it first shows a reminder on how to
   listen to the Quran, in the app's language and in Arabic: ✕ shows it
   again at the next launch, □ not again until the app is installed
   anew.
3. Choose a reciter in **Reciters**, then a surah in **Surahs**. The app
   can be closed once the surah plays.

## Controls

| Button | Action |
|---|---|
| ✕ | Play from the selected surah, or pause and resume the one playing; in **Reciters**, choose the reciter; while selecting, select or deselect the row |
| □ | Pause and resume |
| ○ | Stop; while selecting, stop selecting |
| △ | Add the selected surah or reciter to the favourites, or remove it |
| L1 / R1 | Previous / next list: Surahs, Reciters, Favourites, Downloads, Recent |
| L2 / R2 | Previous / next surah |
| ← / → or right stick left / right | Volume |
| Left stick left / right | Jump back / forward (10 s, set in the settings); held, the surah moves on without its recitation being heard in pieces |
| Right stick up / down | A page up / down, page after page while held; in the OPTIONS menu, the text size |
| R3 (right stick pressed) | Search the surahs or the reciters, with the system's keyboard (also in the OPTIONS menu) |
| OPTIONS | Menu of the selected row: favourite, download, delete, select several, the readings shown, the order and the favourites shown, settings; while selecting, what can be done with the rows selected |

✕ and ○ swap on a console set to confirm with ○.

A surah plays with the rest of its list after it: the surahs of the
reciter, the favourites or the downloads. One from **Recent** plays on
into the next surahs of its reciter. Each surah of each reciter starts
again where it was left, unless it was heard to the end (L2 goes back to
its start).

**OPTIONS → Select several** starts with the selected row: ✕ selects or
deselects others, and OPTIONS offers what can be done with them all. A
deletion is always asked first, as is a change of more than three
favourites at once, or of a mix of favourites and others.

## Settings

L1 and R1 go from tab to tab:

- **General**: the language and the theme.
- **Playback**: resuming where each surah was left, the repeat mode, the
  jumps back and forward, the volume step, and the sound while a jump is
  held: silence, a stream, a gentle wind or waves, made by the app
  itself. The remote control page shows and changes them too.
- **Service**: the repositories, the remote control page, and stopping
  the service.

## Remote control page

Turn on **Settings → Service → Remote control** and open the address it shows
(`http://<console address>:8080`) in a browser on the same network. The
page shows the surah playing and its reciter, and controls playback, the
jumps, the volume and the repeat mode, even while the app is closed.

**Settings → Service → Advanced page**, shown once the remote control is on, adds
the app's lists to the page: surahs, reciters, favourites, downloads and
recent surahs, the favourites shown all, downloaded or not.
A click plays a surah with the rest of its list; the page also searches
the surahs and the reciters, adds and removes favourites, downloads a
surah or a whole reciter to the console, and cancels downloads. The app and the page show each other's changes at
once.

The page has no password: it is meant for the home network, and stays off
until it is turned on.

### Quran Companion, the Android app

[Quran Companion](https://github.com/Mikadolebg/Quran-ps4-companion) finds the
consoles of the network whose remote control is on, shows them by name and
opens the one chosen, without an address to type. Its APK is in
[its latest release](https://github.com/Mikadolebg/Quran-ps4-companion/releases/latest).

## Files

Downloads are saved in `/data/Quran/<recitation>/<surah>.mp3`, from
`001.mp3` to `114.mp3`. One not finished has a `.part` and a `.map`
beside it, and goes on from there the next time; cancelling it deletes
them. A surah played without being downloaded streams through
`/data/Quran/.stream`, which the service empties once the surah no longer
plays. Files copied to `/data/Quran` over FTP, under the id of a
recitation, show as downloads too.

## Repositories

The recitations come from repositories: JSON files that list recitations
and the addresses of their files. The package holds this project's
repository ([`data/catalog.json`](data/catalog.json)); the app fetches it
again from GitHub once a day, and **Settings → Service → Repositories** fetches every
repository at once.

To add a repository, write its address on a line of
`/user/home/quran/repositories` (over FTP), then choose
**Settings → Service → Repositories**. A repository looks like this:

```json
{"format": "quran-repo/1", "name": "My recitations", "recitations": [
  {"id": "reciter-name-hafs-murattal", "reciter": "Reciter Name",
   "reciter_ar": "...", "riwaya": "hafs", "style": "murattal",
   "surahs": "1-114",
   "urls": ["https://example.com/quran/{sss}.mp3",
            "https://mirror.example.org/quran/{s}.mp3"]}]}
```

| Field | |
|---|---|
| `id` | Lowercase letters, digits and hyphens. It names the folder of the files and the favourites; a recitation of an id already known adds its addresses to that one's |
| `reciter`, `reciter_ar` | The reciter's name, in English and in Arabic |
| `riwaya` | `hafs`, `warsh`, `qalun`, `duri-abu-amr`... |
| `style` | `murattal`, `mujawwad`, `muallim` (teaching) or `other` |
| `surahs` | The surahs it has: `1-114`, or a list such as `1,2,5-9` |
| `urls` | Up to 4 addresses of the same files, tried in order. `{sss}` is the surah's number on three digits, `{s}` without padding |

Other fields are skipped. A repository holds 4 MB at most.

`tools/catalog.py` makes this project's repository from the catalogs of
the three providers, and `data/aliases.json` says which of their entries
are the same recitation.

## How it works

The package holds two programs: the app, and the service (`eboot2.bin`).
The app asks the system's audio server to run the service as its
companion, the way the server runs Spotify's. The service plays through
the server's background audio port, so it is heard during games and shows
in the quick menu, and the audio coprocessor decodes the MP3 files
(`sceAudiodec`). The service also downloads, over HTTPS (Mbed TLS, with
Mozilla's root certificates), in blocks of 64 KB: a read of a block not
yet there waits for it, and a jump in the surah asks for its place first.
The app shows the lists and sends commands. Both log to
`/user/home/quran/quran.log`.

## Building

Run `build\build.bat` on Windows (through WSL) or `build/build.sh` on Linux.
The package is written to `out/`. The OpenOrbis toolchain, Mbed TLS and the
root certificates come from pinned sources (`build/pins.env`); what is
missing is downloaded on the first build.

| Command | Result |
|---|---|
| `build.sh test` | Host tests under AddressSanitizer, UBSan and ThreadSanitizer, several at a time; only the sources changed since the last run are compiled again |
| `build.sh render` | Every screen of the app rendered into `out/renders/` |
| `build.sh save-toolchain` | The toolchain kept in `build/toolchain/` (about 5 GB), for offline builds |
| `build.sh fuzz [seconds]` | libFuzzer on the audio file readers and the JSON parser (60 s each by default) |

The renders need the console's fonts, which are not included: copy the
fonts listed in `tools/render/render.c` from `/preinst/common/font/` on the
console to `build/fonts/`.

## Translations

The texts are in `i18n/<code>.json`, English (`en.json`) being the
reference; a text a language lacks shows in English.
`python3 tools/i18n.py check` lists what each language lacks. A translation
keeps the `%d` and `%s` of the English text, in the same order. A key
ending in `_one` is the text for a count of 1, for languages that have one
(`"%zu favourite"`); other languages write the main key so that it suits
any count. To add a language, add it to `i18n/languages.json` and write
its file.

## License

[GPLNC-1.0](LICENSE): the [GNU GPL, version 3](docs/GPL-3.0.txt), plus the
[No-Claude Clause](https://github.com/CodeOfMe/GPLNC), which grants no right
to Anthropic, its models or its products. Anyone else may use, study, change
and share the code; a version that is distributed comes with its source,
under the same license. It covers every version, 1.0 included.

What others made keeps its own terms, and is not covered: libjbc
(`common/libjbc/`) and the Nix recipes of the toolchain
(`build/openorbis/oo_nixos/`); the OpenOrbis toolchain (GPL-3.0), Mbed TLS
(Apache-2.0) and Mozilla's root certificates (MPL-2.0), which the build
takes from outside; and the recitations, which are their reciters' and
publishers'.

## Credits

- Recitations: [mp3quran.net](https://mp3quran.net),
  [QuranicAudio](https://quranicaudio.com) and
  [Islamic Network](https://alquran.cloud)
- Names and meanings of the surahs: [Quran.com](https://quran.com),
  checked against [Tanzil](https://tanzil.net)'s data
- Built on [BackSound](https://github.com/Mikadolebg/BackSound)
- Sandbox escape: [sleirsgoevy/ps4-libjbc](https://github.com/sleirsgoevy/ps4-libjbc),
  with the escape of [ps4-hamachi](https://github.com/Mikadolebg/ps4-hamachi)
- Toolchain: [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
- TLS: [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache-2.0), with
  [Mozilla's root certificates](https://curl.se/docs/caextract.html)
