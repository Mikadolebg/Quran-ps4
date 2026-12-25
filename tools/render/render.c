/* Host renders of the app's screens: the real ui.c, canvas.c, font.c and
   text.c draw each scenario into a 1920 x 1080 image, saved as a PNG (half
   size unless --full) to check the screens before a console test: every
   scenario in English at each text size, then the main screens in every
   other language (named after its code: fr_surahs@30). The lists show
   the real catalog, with favourites and downloads made up here.

   usage: render FONT_DIR CATALOG OUT_DIR [--full]
   FONT_DIR holds the console's fonts (kFonts, from /preinst/common/font);
   CATALOG is data/catalog.json. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "data.h"
#include "font.h"
#include "i18n.h"
#include "theme.h"
#include "ui.h"

static const struct
{
    int slot;
    const char* file;
} kFonts[] = {
    {FONT_REGULAR, "SST-Roman.otf"},
    {FONT_MEDIUM, "SST-Medium.otf"},
    {FONT_ARABIC, "SSTArabic-Roman.otf"},
    {FONT_ARABIC_MEDIUM, "SSTArabic-Medium.otf"},
    {FONT_JAPANESE, "SSTJpPro-Regular.otf"},
    {FONT_CHINESE, "DFHEI5-SONY.ttf"},
    {FONT_KOREAN, "SCEPS4Yoongd-Medium.otf"},
};

#define W 1920
#define H 1080

static uint32_t crc_table[256];

static void crc_init(void)
{
    for(uint32_t n = 0; n < 256; n++)
    {
        uint32_t c = n;
        for(int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc(uint32_t c, const uint8_t* p, size_t n)
{
    for(size_t i = 0; i < n; i++)
        c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c;
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = (uint8_t)v;
}

static void chunk(FILE* f, const char* type, const uint8_t* data, size_t n)
{
    uint8_t hdr[8];
    put32(hdr, (uint32_t)n);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if(n)
        fwrite(data, 1, n, f);
    uint32_t c = crc(0xffffffffu, hdr + 4, 4);
    c = crc(c, data, n) ^ 0xffffffffu;
    uint8_t t[4];
    put32(t, c);
    fwrite(t, 1, 4, f);
}

/* RGB PNG with stored (uncompressed) deflate blocks: no zlib needed. */
static void write_png(const char* path, const uint32_t* px, int w, int h)
{
    size_t raw_n = (size_t)h * (1 + 3 * (size_t)w);
    uint8_t* raw = malloc(raw_n);
    for(int y = 0; y < h; y++)
    {
        uint8_t* r = raw + (size_t)y * (1 + 3 * (size_t)w);
        r[0] = 0;
        for(int x = 0; x < w; x++)
        {
            uint32_t v = px[(size_t)y * w + x];
            r[1 + 3 * x] = v >> 16, r[2 + 3 * x] = v >> 8, r[3 + 3 * x] = (uint8_t)v;
        }
    }
    size_t blocks = (raw_n + 65534) / 65535;
    uint8_t* z = malloc(2 + raw_n + blocks * 5 + 4);
    size_t zn = 0;
    z[zn++] = 0x78, z[zn++] = 0x01;
    uint32_t a = 1, b = 0;
    for(size_t off = 0; off < raw_n; off += 65535)
    {
        size_t len = raw_n - off < 65535 ? raw_n - off : 65535;
        z[zn++] = off + len == raw_n;
        z[zn++] = (uint8_t)len, z[zn++] = (uint8_t)(len >> 8);
        z[zn++] = (uint8_t)~len, z[zn++] = (uint8_t)(~len >> 8);
        memcpy(z + zn, raw + off, len);
        zn += len;
    }
    for(size_t i = 0; i < raw_n; i++)
    {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    put32(z + zn, b << 16 | a);
    zn += 4;
    FILE* f = fopen(path, "wb");
    if(!f)
    {
        perror(path);
        exit(1);
    }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, zn);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
}

static uint32_t g_px[W * H];
static uint32_t g_half[(W / 2) * (H / 2)];
static int g_full;

static void save(struct ui* u, const char* dir, const char* name)
{
    struct canvas c = {g_px, W, H, W};
    ui_draw(u, &c);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.png", dir, name);
    if(g_full)
    {
        write_png(path, g_px, W, H);
        return;
    }
    for(int y = 0; y < H / 2; y++)
        for(int x = 0; x < W / 2; x++)
        {
            uint32_t s[4] = {g_px[(2 * y) * W + 2 * x], g_px[(2 * y) * W + 2 * x + 1], g_px[(2 * y + 1) * W + 2 * x],
                             g_px[(2 * y + 1) * W + 2 * x + 1]};
            uint32_t r = 0, g = 0, b = 0;
            for(int k = 0; k < 4; k++)
                r += (s[k] >> 16) & 255, g += (s[k] >> 8) & 255, b += s[k] & 255;
            g_half[y * (W / 2) + x] = (r / 4) << 16 | (g / 4) << 8 | (b / 4);
        }
    write_png(path, g_half, W / 2, H / 2);
}

/* The recitations the scenarios use, from the real catalog. */
#define ALAFASY  "mishary-rashid-alafasy-hafs-murattal"
#define BASIT    "abdul-basit-abdul-samad-hafs-mujawwad"
#define HUSARY_W "mahmoud-khalil-al-husary-warsh-murattal"
#define SUDAIS   "abdul-rahman-al-sudais-hafs-murattal"
#define PARTIAL  "abdullah-al-burimi-hafs-murattal" /* 1, 19, 23-25... */

static struct favourite kFav[] = {
    {ALAFASY, 18, 1734000000}, {ALAFASY, 36, 1734100000}, {BASIT, 55, 1734200000},
    {HUSARY_W, 1, 1734300000}, {SUDAIS, 67, 1734400000}, {SUDAIS, 112, 1734500000},
};
/* In the app's order: the catalog's (by reciter), then the surah. */
static struct file_item kFiles[] = {
    {BASIT, 55, FILE_FAILED, 1048576, 28311552},   {SUDAIS, 1, FILE_WHOLE, 802816, 802816},
    {SUDAIS, 112, FILE_WHOLE, 196608, 196608},     {ALAFASY, 18, FILE_WHOLE, 19212288, 19212288},
    {ALAFASY, 36, FILE_ACTIVE, 4718592, 11010048}, {ALAFASY, 67, FILE_WAITING, 0, -1},
};

static char kFavReciters[][QR_ID_MAX] = {ALAFASY, BASIT};

/* Played lately, the latest first: Al-Kahf playing, three left partway. */
static const struct recent kRecent[] = {
    {ALAFASY, 18, 0, 1873000},       {"maher-al-muaiqly-hafs-murattal", 2, 1421000, 9180000},
    {BASIT, 55, 0, 1300000},         {SUDAIS, 67, 312000, 600000},
    {ALAFASY, 36, 95000, 1302000},   {HUSARY_W, 1, 0, 50000},
    {"saad-al-ghamdi-hafs-murattal", 112, 0, 30000},
};

static struct data g_full_data, g_empty_data;

static void fill_status(struct qr_status* st, uint32_t state, const char* id, int surah, int64_t pos, int64_t dur)
{
    memset(st, 0, sizeof(*st));
    st->state = state;
    st->repeat = QR_REPEAT_QUEUE;
    st->volume = 70;
    st->position_ms = pos;
    st->duration_ms = dur;
    st->seek_back_s = st->seek_forward_s = QR_SEEK_STEP_DEFAULT;
    st->surah = (uint32_t)surah;
    st->queue_index = surah - 1;
    st->queue_length = SURAH_COUNT;
    snprintf(st->recitation, sizeof(st->recitation), "%s", id);
    st->buffered = UINT64_MAX; /* a file on the console */
}

/* The list screen with the service up, on tab, its focus at row focus. */
static void browse(struct ui* u, struct data* d, int px, int tab, size_t focus)
{
    ui_free(u);
    ui_init(u, d, px, 1);
    ui_choose_recitation(u, ALAFASY);
    ui_data_changed(u);
    u->screen = UI_BROWSE;
    u->service_up = 1;
    u->tab = tab;
    u->focus[tab] = focus;
}

/* Al-Kahf playing, a third of the way. */
static void playing(struct ui* u, int px, int tab, size_t focus)
{
    browse(u, &g_full_data, px, tab, focus);
    struct qr_status st;
    fill_status(&st, QR_STATE_PLAYING, ALAFASY, 18, 612000, 1873000);
    ui_status(u, &st);
}

static void failed(struct ui* u, int px)
{
    browse(u, &g_full_data, px, TAB_SURAHS, 0);
    u->screen = UI_FAILED;
    snprintf(u->message, sizeof(u->message), "%s", T("app.no_start"));
    snprintf(u->detail, sizeof(u->detail), T("app.service_launch"), 0x8094000Cu);
}

/* The reciters of one riwaya, through the menu as a user would. */
static void reciters_of(struct ui* u, const char* riwaya)
{
    for(int i = 0; i < 64 && strcmp(u->riwaya, riwaya) != 0; i++)
        ui_key(u, KEY_RIGHT);
}

/* The menu open, its focus on item (enum menu_item). */
static void menu_on(struct ui* u, int item)
{
    ui_key(u, KEY_OPTIONS);
    for(int i = 0; i < u->menu_count; i++)
        if(u->menu[i] == item)
            u->menu_focus = i;
}

/* The main screens in language lang, at 30 pixels. */
static void language_scenarios(const char* dir, int lang)
{
    struct ui u = {0};
    char name[64];
    const char* code = i18n_langs[lang].code;
#define SAVE(label) (snprintf(name, sizeof(name), "%s_%s@30", code, label), save(&u, dir, name))
    playing(&u, 30, TAB_SURAHS, 17);
    ui_set_language(&u, lang, 0);
    SAVE("surahs");
    /* The most hints there are, at the largest size. */
    playing(&u, 36, TAB_SURAHS, 18);
    ui_set_language(&u, lang, 0);
    snprintf(name, sizeof(name), "%s_surahs@36", code);
    save(&u, dir, name);
    playing(&u, 30, TAB_RECITERS, 0);
    ui_set_language(&u, lang, 0);
    menu_on(&u, MENU_RIWAYA);
    reciters_of(&u, "warsh");
    SAVE("menu_riwaya");
    playing(&u, 30, TAB_FAVOURITES, 1);
    ui_set_language(&u, lang, 0);
    SAVE("favourites");
    playing(&u, 30, TAB_RECENT, 1);
    ui_set_language(&u, lang, 0);
    u.st.resume = 1;
    SAVE("recent");
    /* Rows chosen, a mix of favourites and others, and the questions. */
    playing(&u, 30, TAB_SURAHS, 17);
    ui_set_language(&u, lang, 0);
    menu_on(&u, MENU_SELECT);
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_SURAHS] = 18;
    ui_key(&u, KEY_CROSS);
    SAVE("selecting");
    menu_on(&u, MENU_SEL_FAVOURITE);
    SAVE("selecting_menu");
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_favourites");
    ui_key(&u, KEY_CIRCLE);
    ui_key(&u, KEY_CIRCLE);
    playing(&u, 30, TAB_DOWNLOADS, 1);
    ui_set_language(&u, lang, 0);
    menu_on(&u, MENU_SELECT);
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_DOWNLOADS] = 2;
    ui_key(&u, KEY_CROSS);
    menu_on(&u, MENU_SEL_DELETE);
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_delete_many");
    ui_key(&u, KEY_CIRCLE);
    ui_key(&u, KEY_CIRCLE);
    u.focus[TAB_DOWNLOADS] = 3;
    menu_on(&u, MENU_DELETE);
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_delete");
    ui_key(&u, KEY_CIRCLE);
    playing(&u, 30, TAB_DOWNLOADS, 4);
    ui_set_language(&u, lang, 0);
    SAVE("downloads");
    u.options_open = 1;
    u.options_tab = 2; /* the service */
    u.options_focus = 0; /* the repositories */
    SAVE("options");
    u.options_focus = 1; /* the remote control, on */
    u.st.web_port = 8080;
    snprintf(u.address, sizeof(u.address), "192.168.0.11");
    SAVE("options_web");
    browse(&u, &g_empty_data, 30, TAB_DOWNLOADS, 0);
    ui_set_language(&u, lang, 0);
    SAVE("empty");
    failed(&u, 30);
    ui_set_language(&u, lang, 0);
    SAVE("failed");
    browse(&u, &g_full_data, 30, TAB_SURAHS, 0);
    ui_set_language(&u, lang, 0);
    u.notice_open = 1;
    SAVE("notice");
    playing(&u, 30, TAB_SURAHS, 35);
    ui_set_language(&u, lang, 0);
    u.st.state = QR_STATE_STOPPED;
    u.st.error_site = QR_ERR_NETWORK;
    u.st.error = 5;
    SAVE("error");
#undef SAVE
    ui_free(&u);
}

/* The main screens in theme t, in English at 30 pixels. */
static void theme_scenarios(const char* dir, int t)
{
    struct ui u = {0};
    char name[96];
    const char* label = themes[t].name + strlen("themes.");
    theme_use(t);
#define SAVE(what) (snprintf(name, sizeof(name), "theme-%s_%s@30", label, what), save(&u, dir, name))
    playing(&u, 30, TAB_SURAHS, 35);
    u.st.surah = 36;
    u.st.queue_index = 35;
    u.st.position_ms = 95000;
    u.st.duration_ms = 1302000;
    u.st.buffered = 0x7ffffffull;
    SAVE("surahs");
    playing(&u, 30, TAB_RECITERS, 0);
    menu_on(&u, MENU_RIWAYA);
    reciters_of(&u, "warsh");
    SAVE("menu_riwaya");
    playing(&u, 30, TAB_DOWNLOADS, 4);
    SAVE("downloads");
    u.options_open = 1;
    u.options_tab = 0;
    u.options_focus = 1; /* the theme */
    SAVE("options");
    browse(&u, &g_empty_data, 30, TAB_FAVOURITES, 0);
    SAVE("empty");
    browse(&u, &g_full_data, 30, TAB_SURAHS, 0);
    u.notice_open = 1;
    SAVE("notice");
    browse(&u, &g_full_data, 30, TAB_SURAHS, 0);
    u.screen = UI_STARTING;
    u.service_up = 0;
    snprintf(u.message, sizeof(u.message), "%s", T("app.starting"));
    SAVE("starting");
#undef SAVE
    ui_free(&u);
    theme_use(THEME_DAYLIGHT);
}

static void scenarios(const char* dir, int px)
{
    char name[64];
    struct ui u = {0};
#define SAVE(label) (snprintf(name, sizeof(name), "%s@%d", label, px), save(&u, dir, name))

    browse(&u, &g_full_data, px, TAB_SURAHS, 0);
    u.screen = UI_STARTING;
    u.service_up = 0;
    snprintf(u.message, sizeof(u.message), "%s", T("app.starting"));
    SAVE("starting");

    playing(&u, px, TAB_SURAHS, 17);
    SAVE("surahs_playing");
    u.focus[TAB_SURAHS] = 35; /* another track than the one playing: more hints */
    SAVE("surahs_other");
    u.focus[TAB_SURAHS] = 110;
    SAVE("surahs_scrolled");
    u.st.state = QR_STATE_PAUSED;
    u.st.volume = 35;
    u.st.repeat = QR_REPEAT_OFF;
    SAVE("surahs_paused");

    /* Al-Baqarah streamed: the start loaded, and a part further on
       after a jump. */
    playing(&u, px, TAB_SURAHS, 1);
    u.st.surah = 2;
    u.st.queue_index = 1;
    u.st.position_ms = 1520000;
    u.st.duration_ms = 9180000;
    u.st.buffered = 0x7ffull | 0xfull << 10;
    SAVE("surahs_streaming");

    /* Ya-Sin downloading while it plays: its progress around the button. */
    playing(&u, px, TAB_SURAHS, 35);
    u.st.surah = 36;
    u.st.queue_index = 35;
    u.st.position_ms = 95000;
    u.st.duration_ms = 1302000;
    u.st.buffered = 0x7ffffffull;
    SAVE("surahs_downloading");

    /* Al-Mulk asked for and not yet there: the card says it waits. */
    playing(&u, px, TAB_SURAHS, 66);
    u.st.surah = 67;
    u.st.queue_index = 66;
    u.st.position_ms = 0;
    u.st.duration_ms = 0;
    u.st.buffered = 0;
    u.st.waiting = 1;
    SAVE("surahs_waiting");

    playing(&u, px, TAB_SURAHS, 1);
    ui_choose_recitation(&u, PARTIAL);
    SAVE("surahs_partial");

    playing(&u, px, TAB_SURAHS, 35);
    u.st.state = QR_STATE_STOPPED;
    u.st.error_site = QR_ERR_NETWORK;
    u.st.error = 5;
    SAVE("surahs_error");

    /* The favourite reciters at the top, a line under them. */
    playing(&u, px, TAB_RECITERS, 2);
    SAVE("reciters_favourites");
    /* The searches: the reciters by a name, the surahs by one, and one
       that finds nothing. */
    ui_search(&u, "ghamdi");
    SAVE("reciters_search");
    ui_search(&u, "");
    u.tab = TAB_SURAHS;
    ui_search(&u, "al-a");
    SAVE("surahs_search");
    ui_search(&u, "xyz");
    SAVE("surahs_search_none");
    ui_search(&u, "");
    u.tab = TAB_RECITERS;

    playing(&u, px, TAB_RECITERS, 0);
    for(size_t i = u.reciters_favs; i < u.nreciters; i++)
        if(!strcmp(g_full_data.catalog.list[u.reciters[i]].id, ALAFASY))
            u.focus[TAB_RECITERS] = i;
    SAVE("reciters");
    menu_on(&u, MENU_RIWAYA);
    reciters_of(&u, "warsh");
    SAVE("reciters_menu_riwaya");
    ui_key(&u, KEY_CIRCLE);
    SAVE("reciters_warsh");

    playing(&u, px, TAB_FAVOURITES, 0);
    data_sort_favourites(&g_full_data, FAV_BY_SURAH);
    ui_data_changed(&u);
    SAVE("favourites_by_surah");
    data_sort_favourites(&g_full_data, FAV_BY_RECITER);
    ui_data_changed(&u);
    SAVE("favourites_by_reciter");
    menu_on(&u, MENU_ORDER);
    SAVE("favourites_menu_order");
    data_sort_favourites(&g_full_data, FAV_BY_SURAH);
    ui_data_changed(&u);

    /* The favourites shown: those downloaded, the menu's row, and none
       downloaded at all. */
    playing(&u, px, TAB_FAVOURITES, 0);
    u.fav_filter = FAV_SHOW_DOWNLOADED;
    ui_data_changed(&u);
    SAVE("favourites_downloaded");
    menu_on(&u, MENU_FILTER);
    SAVE("favourites_menu_filter");
    u.menu_open = 0;
    struct data no_files = g_full_data;
    no_files.nfiles = 0;
    browse(&u, &no_files, px, TAB_FAVOURITES, 0);
    u.fav_filter = FAV_SHOW_DOWNLOADED;
    ui_data_changed(&u);
    SAVE("favourites_downloaded_none");

    /* The tracks played last: a line under the five latest, where each
       goes on from; none yet. */
    playing(&u, px, TAB_RECENT, 1);
    u.st.resume = 1;
    SAVE("recent");
    u.focus[TAB_RECENT] = 6;
    SAVE("recent_older");
    browse(&u, &g_empty_data, px, TAB_RECENT, 0);
    SAVE("recent_empty");

    /* Rows chosen: their boxes, the menu of what they allow, the
       questions before a mix of favourites or a deletion. */
    playing(&u, px, TAB_SURAHS, 17);
    menu_on(&u, MENU_SELECT);
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_SURAHS] = 18;
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_SURAHS] = 35;
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_SURAHS] = 36;
    SAVE("selecting");
    menu_on(&u, MENU_SEL_FAVOURITE);
    SAVE("selecting_menu");
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_favourites");
    ui_key(&u, KEY_CIRCLE);
    menu_on(&u, MENU_SEL_DELETE);
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_delete_selected_one");
    ui_key(&u, KEY_CIRCLE);
    ui_key(&u, KEY_CIRCLE);
    playing(&u, px, TAB_DOWNLOADS, 1);
    menu_on(&u, MENU_SELECT);
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_DOWNLOADS] = 2;
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_DOWNLOADS] = 3;
    ui_key(&u, KEY_CROSS);
    menu_on(&u, MENU_SEL_DELETE);
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_delete_many");
    ui_key(&u, KEY_CIRCLE);
    ui_key(&u, KEY_CIRCLE);
    menu_on(&u, MENU_DELETE);
    ui_key(&u, KEY_CROSS);
    SAVE("confirm_delete");
    ui_key(&u, KEY_CIRCLE);
    playing(&u, px, TAB_RECITERS, 0);
    menu_on(&u, MENU_SELECT);
    ui_key(&u, KEY_CROSS);
    u.focus[TAB_RECITERS] = 4;
    ui_key(&u, KEY_CROSS);
    SAVE("reciters_selecting");
    ui_key(&u, KEY_CIRCLE);

    playing(&u, px, TAB_DOWNLOADS, 4);
    SAVE("downloads");
    menu_on(&u, MENU_CANCEL);
    SAVE("downloads_menu_active");
    u.menu_open = 0;
    u.focus[TAB_DOWNLOADS] = 3;
    menu_on(&u, MENU_DELETE);
    SAVE("downloads_menu_whole");
    u.menu_open = 0;
    u.focus[TAB_DOWNLOADS] = 0;
    menu_on(&u, MENU_DOWNLOAD);
    SAVE("downloads_menu_failed");

    playing(&u, px, TAB_SURAHS, 18);
    menu_on(&u, MENU_FAVOURITE);
    SAVE("surahs_menu");

    browse(&u, &g_empty_data, px, TAB_FAVOURITES, 0);
    SAVE("favourites_empty");
    u.tab = TAB_DOWNLOADS;
    SAVE("downloads_empty");
    u.tab = TAB_RECITERS;
    SAVE("reciters_empty");

    playing(&u, px, TAB_SURAHS, 17);
    u.options_open = 1;
    u.st.resume = 1;
    u.st.scrub_sound = QR_SCRUB_WAVES;
    /* Each row on its tab: the tab, the row's place in it. */
    static const struct
    {
        int tab, place;
        const char* name;
    } kRows[] = {
        {0, 0, "options_language"},     {0, 1, "options_theme"},        {1, 0, "options_resume"},
        {1, 1, "options_repeat"},       {1, 2, "options_seek_back"},    {1, 3, "options_seek_forward"},
        {1, 4, "options_volume_step"},  {1, 5, "options_scrub_sound"},  {2, 0, "options_repositories"},
        {2, 1, "options_web"},          {2, 2, "options_stop"},
    };
    for(size_t i = 0; i < sizeof(kRows) / sizeof(kRows[0]); i++)
    {
        u.options_tab = kRows[i].tab;
        u.options_focus = kRows[i].place;
        u.options_top = u.options_shown = 0;
        SAVE(kRows[i].name);
    }
    /* The remote control on: the address to open, and the advanced
       page's switch below it. */
    u.options_tab = 2;
    u.options_focus = 1;
    u.st.web_port = 8080;
    snprintf(u.address, sizeof(u.address), "192.168.0.11");
    SAVE("options_web_on");
    u.options_focus = 2;
    u.st.web_advanced = 1;
    SAVE("options_web_advanced");
    u.st.web_advanced = 0;
    u.st.web_port = 0;
    u.options_open = 0;

    browse(&u, &g_full_data, px, TAB_SURAHS, 0);
    u.service_up = 0;
    SAVE("service_stopped");

    failed(&u, px);
    SAVE("failed");

    /* The notice after an install, over the starting screen. */
    browse(&u, &g_full_data, px, TAB_SURAHS, 0);
    u.screen = UI_STARTING;
    u.notice_open = 1;
    SAVE("notice");

    browse(&u, &g_full_data, px, TAB_SURAHS, 17);
    u.enter_cross = 0;
    struct qr_status st;
    fill_status(&st, QR_STATE_PLAYING, ALAFASY, 18, 612000, 1873000);
    ui_status(&u, &st);
    SAVE("circle_confirms");
#undef SAVE
    ui_free(&u);
}

static char* read_all(const char* path, size_t* len)
{
    FILE* f = fopen(path, "rb");
    if(!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = n > 0 ? malloc((size_t)n) : NULL;
    if(text && fread(text, 1, (size_t)n, f) != (size_t)n)
    {
        free(text);
        text = NULL;
    }
    fclose(f);
    *len = (size_t)n;
    return text;
}

int main(int argc, char** argv)
{
    if(argc < 4)
    {
        fprintf(stderr, "usage: render FONT_DIR CATALOG OUT_DIR [--full]\n");
        return 2;
    }
    g_full = argc > 4 && !strcmp(argv[4], "--full");
    crc_init();
    if(font_init() != 0)
        return 1;
    for(size_t i = 0; i < sizeof(kFonts) / sizeof(kFonts[0]); i++)
    {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", argv[1], kFonts[i].file);
        if(font_add(kFonts[i].slot, path) != 0)
        {
            fprintf(stderr, "render: %s not loaded\n", path);
            return 1;
        }
    }
    size_t len;
    char* text = read_all(argv[2], &len);
    if(!text || catalog_add(&g_full_data.catalog, text, len, 0) <= 0)
    {
        fprintf(stderr, "render: %s not read\n", argv[2]);
        return 1;
    }
    free(text);
    catalog_sort(&g_full_data.catalog);
    g_full_data.fav = kFav;
    g_full_data.nfav = sizeof(kFav) / sizeof(kFav[0]);
    g_full_data.fav_reciters = kFavReciters;
    g_full_data.nfav_reciters = sizeof(kFavReciters) / sizeof(kFavReciters[0]);
    g_full_data.files = kFiles;
    g_full_data.nfiles = sizeof(kFiles) / sizeof(kFiles[0]);
    g_full_data.disk_bytes = 19212288 + 802816 + 196608;
    memcpy(g_full_data.recent, kRecent, sizeof(kRecent));
    g_full_data.nrecent = sizeof(kRecent) / sizeof(kRecent[0]);
    data_sort_favourites(&g_full_data, FAV_BY_SURAH);
    static const int sizes[] = {30, 33, 36};
    i18n_use(0);
    /* The theme of a first install (app/main.c). */
    theme_use(THEME_DAYLIGHT);
    for(int i = 0; i < 3; i++)
        scenarios(argv[3], sizes[i]);
    for(size_t l = 1; l < i18n_lang_count; l++)
        language_scenarios(argv[3], (int)l);
    i18n_use(0);
    for(int t = 0; t < THEME_COUNT; t++)
        theme_scenarios(argv[3], t);
    catalog_free(&g_full_data.catalog);
    return 0;
}
