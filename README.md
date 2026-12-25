# Quran-ps4

Listen to the Quran on a jailbroken PS4. It keeps playing when you close the
app, even with something else running on the console.

![Al-Kahf playing in the list of surahs](docs/screenshots/surahs.png)

I didn't want a Quran app that stops working the day its server goes down.
This one gets its recitations from [mp3quran.net](https://mp3quran.net),
[QuranicAudio](https://quranicaudio.com) and
[Islamic Network](https://alquran.cloud), which have been around for years.
The best-known reciters are on at least two of them: if one is down, the
other takes over.

- 389 recitations, in Hafs, Warsh, Qalun, Ad-Duri and 15 other riwayat
- Stream, or download a surah or a whole reciter to listen offline
- Each surah resumes where you stopped, reciter by reciter
- Favourites, recent surahs, and a search that understands `18`, `kahf` and
  `الكهف`
- Play, pause and skip from the quick menu
- Remote control from a browser, or from
  [Quran Companion](https://github.com/Mikadolebg/Quran-ps4-companion) on
  Android
- 15 languages

<p>
  <img src="docs/screenshots/reciters.png" alt="Reciters, favourites first" width="49%">
  <img src="docs/screenshots/recent.png" alt="Recent surahs" width="49%">
</p>

## Install

You need a PS4 with GoldHEN. I have only tested it on firmware 10.50.

1. Get the `.pkg` from the
   [latest release](https://github.com/Mikadolebg/Quran-ps4/releases/latest)
   and install it with GoldHEN's Package Installer.
2. Open Quran, pick a reciter, then a surah. Once it plays, you can close the
   app.

## Before you listen

The Quran is the word of Allah, not background noise. If you listen while
playing, turn the game's music off, and be careful what you play. The app
says so too, after each install.

## Controls

| Button | |
|---|---|
| ✕ | Play or pause, choose a reciter |
| □ | Pause |
| ○ | Stop |
| △ | Add to favourites |
| L1 / R1 | Change list |
| L2 / R2 | Previous / next surah |
| ← / →, or right stick ← / → | Volume |
| Left stick ← / → | Rewind / fast forward |
| Right stick ↑ / ↓ | Page up / down |
| R3 | Search |
| OPTIONS | Download, delete, select several, settings |

✕ and ○ are swapped on consoles where ○ confirms.

## Themes

Daylight is the default. Change it in **Settings → General**.

<table>
  <tr>
    <td align="center" width="50%"><img src="docs/screenshots/theme-daylight.png" alt=""><br>Daylight</td>
    <td align="center" width="50%"><img src="docs/screenshots/theme-night.png" alt=""><br>Night</td>
  </tr>
  <tr>
    <td align="center" width="50%"><img src="docs/screenshots/theme-emerald.png" alt=""><br>Emerald</td>
    <td align="center" width="50%"><img src="docs/screenshots/theme-sand.png" alt=""><br>Sand</td>
  </tr>
</table>

## Remote control

Turn on **Settings → Service → Remote control** and open the address it shows
on your phone or computer. With **Advanced page** on, you can also browse,
download and manage your favourites from there.

On Android, [Quran Companion](https://github.com/Mikadolebg/Quran-ps4-companion)
finds the console for you.

There is no password, so only use it on a network you trust.

## More

- [Add your own recitations](docs/repositories.md)
- [Build it, translate it](docs/building.md)

## License

[GPLNC-1.0](LICENSE): the GPL-3.0 plus the
[No-Claude Clause](https://github.com/CodeOfMe/GPLNC).

It doesn't cover the work of others: libjbc, the Nix recipes in
`build/openorbis/oo_nixos/`, OpenOrbis, Mbed TLS, Mozilla's certificates, and
of course the recitations, which belong to their reciters and publishers.

## Thanks

- mp3quran.net, QuranicAudio and Islamic Network, for the recitations
- [Quran.com](https://quran.com) and [Tanzil](https://tanzil.net), for the
  surahs' names and data
- [sleirsgoevy](https://github.com/sleirsgoevy/ps4-libjbc), for libjbc
- [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) and
  [Mbed TLS](https://github.com/Mbed-TLS/mbedtls)

The background playback comes from
[BackSound](https://github.com/Mikadolebg/BackSound), my audio player for the
PS4.
