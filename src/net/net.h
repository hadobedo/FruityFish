// net.h - HTTP(S) on the console (libSceHttp + libSceSsl).
// From FruitBasket (apps/fruitbasket/net.h, same author, GPL-3.0). Changes for FruityFish: request headers,
// a streaming reader (net_open / net_read / net_close), thread-safe init, timeouts.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { NET_ESETUP = -1, NET_ECONNECT = -2, NET_ETOOBIG = -3 };
extern char net_why[96];   // the last failure's library codes (for the log; shared by threads, best effort)

// One GET into memory. 0: *out (malloc'd, NUL-terminated, the caller frees) holds *n bytes.
// > 0: the HTTP status (not 200). < 0: NET_E*. got: bytes so far, may be NULL. max: the largest body accepted.
// headers: NULL or "Name: value\r\n" lines.
int net_get(const char *url, const char *headers, uint8_t **out, size_t *n, size_t max, volatile uint32_t *got);
int net_post(const char *url, const char *headers, const char *body, uint8_t **out, size_t max);

// Streaming GET. net_open returns 0 and *s (any 2xx: 206 for a Range header), or > 0 (HTTP status) / < 0 (NET_E*).
typedef struct net_stream net_stream;
int  net_open(const char *url, const char *headers, net_stream **s);
long net_read(net_stream *s, void *buf, size_t n);   // > 0 bytes, 0 at the end, < 0 error
long long net_length(net_stream *s);                 // Content-Length, -1 if unknown (chunked)
void net_close(net_stream *s);
