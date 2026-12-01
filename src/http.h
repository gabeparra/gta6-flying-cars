#ifndef FLIGHT_HTTP_H
#define FLIGHT_HTTP_H

#include "game_flight_tick.h"
#include "runway.h"
#include <stddef.h>

enum { FLIGHT_HTTP_PORT = 9136 };
typedef struct {
    int listener, client, ticks_left;
    size_t received, response_size, sent;
    char buffer[4096];
    bool shutdown_requested;
    const char *log_ring;
    size_t log_ring_len;
} FlightHttp;

#define FLIGHT_HTTP_CLOSED ((FlightHttp){.listener = -1, .client = -1})

// address is an IPv4 address in host byte order; port 0 asks the OS for a port.
bool flight_http_open(FlightHttp *http, uint32_t address, uint16_t port);
void flight_http_tick(FlightHttp *http, Runway *world);
void flight_http_tick_game(FlightHttp *http, GameFlightState *st, bool attached, uint64_t hook_calls);
void flight_http_close(FlightHttp *http);

#endif
