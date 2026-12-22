#ifndef QURAN_PATHS_H
#define QURAN_PATHS_H

/* Title ID of the app the user launches. Its package also holds the
   background service, as eboot2.bin: the app's companion, which the
   system's audio server (NPXS21007) launches under the title ShellCore
   gives the app at install (NPXS20981 to NPXS20990), the app's param.sfo
   having the category "gdn" (daemon/core.h, app/service.c). */
#define QR_APP_ID "QRAN00001"

/* Host tests put the files below a folder of theirs: -DQR_ROOT='"/tmp/x"'. */
#ifndef QR_ROOT
#define QR_ROOT ""
#endif

/* Data shared by both processes, outside the app sandbox (both leave it
   at startup). */
#define QR_HOME         QR_ROOT "/user/home/quran"
#define QR_SOCKET       QR_HOME "/service.sock"
#define QR_LOG          QR_HOME "/quran.log"
#define QR_UI_CONF      QR_HOME "/ui.conf"
#define QR_SERVICE_CONF QR_HOME "/service.conf"
/* The service's process id, and the digest of the eboot2.bin it runs
   from: the app replaces a service an older package started. */
#define QR_SERVICE_PID QR_HOME "/service.pid"
/* The queue to play, one "id:surah" a line (the app writes it). */
#define QR_QUEUE       QR_HOME "/queue"
/* The downloads under way or failed (the service writes it): one
   "path state held size" a line, path the file's (QR_DATA/<id>/NNN.mp3),
   state as enum fetch_state. */
#define QR_DOWNLOADS   QR_HOME "/downloads"
/* The favourites, one "id:surah added" a line, added in seconds since
   1970: the service writes them while it runs (daemon/favourites.h), the
   app when it does not. */
#define QR_FAVOURITES  QR_HOME "/favourites"
/* The favourite reciters, one recitation id a line, written the same way. */
#define QR_FAV_RECITERS QR_HOME "/favourite_reciters"
/* Where each track was left, one "id:surah ms used duration" a line, used
   larger for a track played later: the service writes it (daemon/
   positions.h), the app reads the tracks played last from it. */
#define QR_POSITIONS   QR_HOME "/positions"
/* The tracks a QR_CMD_SELECTION acts on, one "id:surah" a line, "id:0"
   for a reciter (the app writes it). */
#define QR_SELECTION   QR_HOME "/selection"
/* The repositories added by the user, one URL a line, and their copies:
   repos/N.json for the Nth line, repos/N.etag. */
#define QR_REPOS       QR_HOME "/repositories"
#define QR_REPOS_DIR   QR_HOME "/repos"

/* The catalog shipped in the package, seen from the app outside its
   sandbox, and from the service before it leaves its own. */
#define QR_CATALOG_APP  "/mnt/sandbox/" QR_APP_ID "_000/app0/catalog.json"
/* The package as the system installed it: written again by every
   install, which the notice on how to listen follows (app/main.c). */
#define QR_INSTALLED_PKG "/user/app/" QR_APP_ID "/app.pkg"
#define QR_CATALOG_SELF "/app0/catalog.json"

/* The default online repository: the catalog of this project, which its
   tool keeps up to date (tools/catalog.py). */
#define QR_DEFAULT_REPO "https://raw.githubusercontent.com/Mikadolebg/Quran-ps4/master/data/catalog.json"

/* The recitations' files: QR_DATA/<recitation id>/<surah, 3 digits>.mp3,
   whole, or still downloading beside a .part and a .map. */
#define QR_DATA QR_ROOT "/data/Quran"
/* The surahs played without being downloaded, while they play: deleted
   once they no longer play, and when the service starts. */
#define QR_STREAMS QR_DATA "/.stream"

/* The service in the app's package: seen from the app outside its
   sandbox, and from the service itself before it leaves its own. */
#define QR_SERVICE_EBOOT_APP  "/mnt/sandbox/" QR_APP_ID "_000/app0/eboot2.bin"
#define QR_SERVICE_EBOOT_SELF "/app0/eboot2.bin"

#endif
