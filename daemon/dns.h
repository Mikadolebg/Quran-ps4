#ifndef QURAN_DNS_H
#define QURAN_DNS_H

#include <stddef.h>
#include <stdint.h>

/* Names to IPv4 addresses. The console's own resolver is asked first; when
   it fails (a DNS server set to block hosts, or none), public resolvers are
   asked directly over UDP, so that a recitation's server stays reachable. */

/* The public resolvers asked when the console's own fails: Cloudflare,
   Quad9 and Google, host order. */
#define DNS_PUBLIC_COUNT 3
extern const uint32_t dns_public[DNS_PUBLIC_COUNT];

/* The IPv4 address of host (a name, or "a.b.c.d"), host order, within
   about timeout_ms: 0, or -1 (traced). An answer is kept 10 minutes. */
int dns_resolve(const char* host, uint32_t* ip, int timeout_ms);

/* The kept answer for host is not used again (its address did not
   answer). */
void dns_forget(const char* host);

/* The query for host's A record, with id, into out: its length, or 0 when
   host is not a valid name or out is too small. */
size_t dns_query(uint8_t* out, size_t cap, const char* host, uint16_t id);

/* The first A record of a response to the query id: 0, or -1 when the
   response is not for it, reports an error, has none or is malformed. */
int dns_answer(const uint8_t* msg, size_t len, uint16_t id, uint32_t* ip);

#endif
