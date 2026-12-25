# Adding recitations

Recitations are listed in JSON files called repositories. The app comes with
[data/catalog.json](../data/catalog.json) and updates it from GitHub once a
day.

To add yours, put its URL on a line of `/user/home/quran/repositories` over
FTP, then open **Settings → Service → Repositories** to load it.

```json
{
  "format": "quran-repo/1",
  "name": "My recitations",
  "recitations": [
    {
      "id": "reciter-name-hafs-murattal",
      "reciter": "Reciter Name",
      "reciter_ar": "...",
      "riwaya": "hafs",
      "style": "murattal",
      "surahs": "1-114",
      "urls": [
        "https://example.com/quran/{sss}.mp3",
        "https://mirror.example.org/quran/{s}.mp3"
      ]
    }
  ]
}
```

| Field | |
|---|---|
| `id` | Lowercase letters, digits and hyphens. If the id already exists, your URLs are added to that recitation |
| `reciter`, `reciter_ar` | The reciter's name, in English and Arabic |
| `riwaya` | `hafs`, `warsh`, `qalun`, `duri-abu-amr`... |
| `style` | `murattal`, `mujawwad`, `muallim` or `other` |
| `surahs` | `1-114`, or a list like `1,2,5-9` |
| `urls` | Up to 4, tried in order. `{sss}` gives `001`, `{s}` gives `1` |

A repository can be up to 4 MB.

## Your own files

Downloads go to `/data/Quran/<id>/`, from `001.mp3` to `114.mp3`. You can copy
files there over FTP too: they show up in Downloads if the id is one the app
knows.
