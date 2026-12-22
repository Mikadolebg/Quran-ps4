#ifndef QURAN_SERVER_H
#define QURAN_SERVER_H

#include "player.h"

/* The service's control socket. One client at a time (the app); a new
   connection replaces the previous one. Each client has a thread blocked
   in recv(); statuses are pushed from whichever thread has news, never
   blocking: an app that does not read is dropped. */

struct server;

int server_open(struct server** out, const char* path);
void server_set_player(struct server* s, struct player* p, player_settings_fn on_settings);

/* The commands the service applies itself (QR_CMD_PLAY_QUEUE, DOWNLOAD,
   CANCEL, REPOSITORIES, WEB, LANG, WEB_ADVANCED, FAVOURITE, DELETE: text
   NUL ended), and what it adds to a status beside the player's. */
typedef void (*server_command_fn)(uint32_t command, int32_t arg, const char* text);
typedef void (*server_status_fn)(struct qr_status* st);
void server_set_service(struct server* s, server_command_fn on_command, server_status_fn on_status);

/* Accepts clients until one sends QR_CMD_QUIT, then disconnects the
   client and waits for its thread. */
void server_run(struct server* s);

/* Sends the player's status to the client; player_notify_fn compatible. */
void server_push(void* server);

void server_close(struct server* s);

#endif
