#include "http.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static bool nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool flight_http_open(FlightHttp *http, uint32_t address, uint16_t port)
{
    if (http->listener >= 0)
        return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    struct sockaddr_in endpoint = {
        .sin_family = AF_INET, .sin_addr.s_addr = htonl(address), .sin_port = htons(port)
    };
#ifdef __PROSPERO__
    endpoint.sin_len = sizeof(endpoint);
#endif
    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0 || !nonblocking(fd) ||
        bind(fd, (struct sockaddr *)&endpoint, sizeof(endpoint)) < 0 || listen(fd, 4) < 0) {
        int error = errno;
        close(fd);
        errno = error;
        return false;
    }
    http->listener = fd;
    return true;
}

static void close_client(FlightHttp *http)
{
    if (http->client >= 0)
        close(http->client);
    http->client = -1;
    http->received = http->response_size = http->sent = 0;
}

void flight_http_close(FlightHttp *http)
{
    close_client(http);
    if (http->listener >= 0)
        close(http->listener);
    *http = FLIGHT_HTTP_CLOSED;
}

static const char *parse_request_line(char *line, char **out_method, char **out_path)
{
    char *path = strchr(line, ' ');
    if (!path)
        return "400 Bad Request";
    *path++ = '\0';
    char *version = strchr(path, ' ');
    if (!version)
        return "400 Bad Request";
    *version++ = '\0';
    if (strcmp(version, "HTTP/1.0") && strcmp(version, "HTTP/1.1"))
        return "400 Bad Request";
    *out_method = line;
    *out_path = path;
    return NULL;
}

static const char *apply_tuning_route(const char *path, Tuning *tuning)
{
    // PUT /tuning/{lift|thrust|drag}/<float>
    const char *key = path + 8;
    const char *slash = strchr(key, '/');
    if (!slash)
        return "400 Bad Request";
    size_t key_len = (size_t)(slash - key);
    const char *value = slash + 1;
    char *tail = NULL;
    float setting = strtof(value, &tail);
    if (tail == value || *tail)
        return "400 Bad Request";
    Tuning next = *tuning;
    if (key_len == 4 && strncmp(key, "lift", 4) == 0)
        next.lift = setting;
    else if (key_len == 6 && strncmp(key, "thrust", 6) == 0)
        next.thrust = setting;
    else if (key_len == 4 && strncmp(key, "drag", 4) == 0)
        next.drag = setting;
    else
        return "404 Not Found";
    if (!flight_tuning_valid(next))
        return "400 Bad Request";
    *tuning = next;
    return "200 OK";
}

static const char *route_runway(char *line, Runway *world)
{
    char *method = NULL, *path = NULL;
    const char *err = parse_request_line(line, &method, &path);
    if (err)
        return err;
    if (!strcmp(method, "GET") && !strcmp(path, "/status"))
        return "200 OK";
    if (!strcmp(method, "PUT") && !strncmp(path, "/tuning/", 8))
        return apply_tuning_route(path, &world->tuning);
    return "404 Not Found";
}

static const char *route_game(FlightHttp *http, char *line, GameFlightState *st, bool *want_log)
{
    *want_log = false;
    char *method = NULL, *path = NULL;
    const char *err = parse_request_line(line, &method, &path);
    if (err)
        return err;
    if (!strcmp(method, "GET") && !strcmp(path, "/status"))
        return "200 OK";
    if (!strcmp(method, "GET") && !strcmp(path, "/log")) {
        *want_log = true;
        return "200 OK";
    }
    if (!strcmp(method, "PUT") && !strcmp(path, "/shutdown")) {
        http->shutdown_requested = true;
        return "200 OK";
    }
    if (!strcmp(method, "PUT") && !strncmp(path, "/tuning/", 8))
        return apply_tuning_route(path, &st->tuning);
    if (!strcmp(method, "PUT") && !strncmp(path, "/toggle/", 8)) {
        const char *key = path + 8;
        const char *slash = strchr(key, '/');
        if (!slash)
            return "400 Bad Request";
        size_t key_len = (size_t)(slash - key);
        const char *val = slash + 1;
        bool on;
        if (!strcmp(val, "1") || !strcmp(val, "true"))
            on = true;
        else if (!strcmp(val, "0") || !strcmp(val, "false"))
            on = false;
        else
            return "400 Bad Request";

        if (key_len == 6 && strncmp(key, "flight", 6) == 0) {
            if (st->flight.enabled != on) {
                st->flight.enabled = on;
                if (!on) {
                    st->flight.phase = OFF;
                    st->cruise_active = false;
                    st->has_cmd_vel = false;
                    st->has_prev_cmd_vel = false;
                    st->liftoff_grace_frames = 0;
                    st->prev_z_nudge = 0.0f;
                }
                st->toggle_seq++;
            }
            return "200 OK";
        }
        if (key_len == 6 && strncmp(key, "cruise", 6) == 0) {
            bool next_on = on && st->flight.enabled && !st->car.on_wheels;
            if (st->cruise_active != next_on) {
                st->cruise_active = next_on;
                if (next_on) {
                    float spd = st->forward_mps;
                    if (spd < 24.0f) spd = 24.0f;
                    if (spd > 65.0f) spd = 65.0f;
                    st->cruise_speed_mps = spd;
                    st->cruise_alt_m = st->position.z;
                }
                st->cruise_seq++;
            }
            return "200 OK";
        }
        if (key_len == 12 && strncmp(key, "soft_landing", 12) == 0) {
            if (st->soft_landing != on) {
                st->soft_landing = on;
                st->soft_landing_seq++;
            }
            return "200 OK";
        }
        if (key_len == 9 && strncmp(key, "npc_float", 9) == 0) {
            if (st->npc_float != on) {
                st->npc_float = on;
                st->npc_float_seq++;
            }
            return "200 OK";
        }
        return "404 Not Found";
    }
    return "404 Not Found";
}

static void finish_response(FlightHttp *http, const char *status, const char *body)
{
    http->response_size = (size_t)snprintf(http->buffer, sizeof(http->buffer),
        "HTTP/1.1 %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n%s",
        status, strlen(body), body);
}

static void respond_runway(FlightHttp *http, const Runway *world, const char *status)
{
    char body[512];
    if (!strcmp(status, "200 OK")) {
        Basis axes = flight_basis(&world->car);
        snprintf(body, sizeof(body),
                 "{\"source\":\"standalone-runway\",\"enabled\":%s,\"phase\":\"%s\","
                 "\"on_wheels\":%s,\"altitude_m\":%.3f,\"forward_mps\":%.3f,\"vertical_mps\":%.3f,"
                 "\"pitch_rad\":%.4f,\"bank_rad\":%.4f,\"heading_rad\":%.4f,"
                 "\"lift\":%.4f,\"thrust\":%.4f,\"drag\":%.4f}\n",
                 world->flight.enabled ? "true" : "false", flight_phase_name(world->flight.phase),
                 world->car.on_wheels ? "true" : "false", world->position.z,
                 vec_dot(world->car.velocity, axes.forward), world->car.velocity.z,
                 world->car.pitch, world->car.bank, world->car.heading,
                 world->tuning.lift, world->tuning.thrust, world->tuning.drag);
    } else {
        snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", status);
    }
    finish_response(http, status, body);
}

static void respond_game(FlightHttp *http, const GameFlightState *st,
                         bool attached, uint64_t hook_calls, const char *status)
{
    char body[768];
    if (!strcmp(status, "200 OK")) {
        snprintf(body, sizeof(body),
                 "{\"source\":\"gta6-ps5\",\"attached\":%s,\"in_gameplay\":%s,\"in_vehicle\":%s,"
                 "\"enabled\":%s,\"phase\":\"%s\",\"on_wheels\":%s,"
                 "\"cruise\":%s,\"cruise_speed_mps\":%.2f,"
                 "\"soft_landing\":%s,\"npc_float\":%s,\"npc_floating_count\":%" PRIu32 ","
                 "\"altitude_m\":%.3f,\"forward_mps\":%.3f,\"vertical_mps\":%.3f,"
                 "\"pitch_rad\":%.4f,\"bank_rad\":%.4f,\"heading_rad\":%.4f,"
                 "\"lift\":%.4f,\"thrust\":%.4f,\"drag\":%.4f,"
                 "\"hook_calls\":%" PRIu64 ",\"flight_ticks\":%" PRIu64 "}\n",
                 attached ? "true" : "false",
                 st->in_gameplay ? "true" : "false",
                 st->in_vehicle ? "true" : "false",
                 st->flight.enabled ? "true" : "false",
                 flight_phase_name(st->flight.phase),
                 st->car.on_wheels ? "true" : "false",
                 st->cruise_active ? "true" : "false",
                 st->cruise_speed_mps,
                 st->soft_landing ? "true" : "false",
                 st->npc_float ? "true" : "false",
                 st->npc_floating_count,
                 st->position.z,
                 st->forward_mps,
                 st->vertical_mps,
                 st->car.pitch,
                 st->car.bank,
                 st->car.heading,
                 st->tuning.lift,
                 st->tuning.thrust,
                 st->tuning.drag,
                 hook_calls,
                 st->flight_ticks);
    } else {
        snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", status);
    }
    finish_response(http, status, body);
}

static bool retry_io(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static bool poll_accept_and_recv(FlightHttp *http, bool *request_ready, const char **early_err)
{
    *request_ready = false;
    *early_err = NULL;
    if (http->listener < 0)
        return false;
    if (http->client < 0) {
        http->client = accept(http->listener, NULL, NULL);
        if (http->client < 0)
            return false;
        if (!nonblocking(http->client)) {
            close_client(http);
            return false;
        }
        http->ticks_left = 2 * FLIGHT_HZ;
    }
    if (--http->ticks_left <= 0) {
        close_client(http);
        return false;
    }
    if (!http->response_size) {
        size_t room = sizeof(http->buffer) - http->received - 1;
        ssize_t n = recv(http->client, http->buffer + http->received, room, 0);
        if (n <= 0) {
            if (n == 0 || !retry_io())
                close_client(http);
            return false;
        }
        http->received += (size_t)n;
        http->buffer[http->received] = '\0';
        if (memchr(http->buffer, '\0', http->received)) {
            *early_err = "400 Bad Request";
            *request_ready = true;
        } else if (strstr(http->buffer, "\r\n\r\n")) {
            *strstr(http->buffer, "\r\n") = '\0';
            *request_ready = true;
        } else if ((size_t)n == room) {
            *early_err = "431 Request Header Fields Too Large";
            *request_ready = true;
        } else {
            return false;
        }
    }
    return true;
}

static void pump_send(FlightHttp *http)
{
    ssize_t n = send(http->client, http->buffer + http->sent,
                     http->response_size - http->sent, MSG_NOSIGNAL);
    if (n > 0)
        http->sent += (size_t)n;
    if (http->sent == http->response_size || n == 0 || (n < 0 && !retry_io()))
        close_client(http);
}

void flight_http_tick(FlightHttp *http, Runway *world)
{
    bool ready = false;
    const char *early_err = NULL;
    if (!poll_accept_and_recv(http, &ready, &early_err))
        return;
    if (ready) {
        const char *status = early_err ? early_err : route_runway(http->buffer, world);
        respond_runway(http, world, status);
    }
    pump_send(http);
}

static void respond_log(FlightHttp *http)
{
    const char *src = http->log_ring ? http->log_ring : "(no logs)\n";
    size_t len = http->log_ring ? http->log_ring_len : strlen(src);
    if (len > sizeof(http->buffer) - 256u) {
        src += len - (sizeof(http->buffer) - 256u);
        len = sizeof(http->buffer) - 256u;
    }
    int hdr = snprintf(http->buffer, sizeof(http->buffer),
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n", len);
    if (hdr > 0 && (size_t)hdr + len <= sizeof(http->buffer)) {
        memcpy(http->buffer + hdr, src, len);
        http->response_size = (size_t)hdr + len;
    }
}

void flight_http_tick_game(FlightHttp *http, GameFlightState *st, bool attached, uint64_t hook_calls)
{
    bool ready = false;
    const char *early_err = NULL;
    if (!poll_accept_and_recv(http, &ready, &early_err))
        return;
    if (ready) {
        bool want_log = false;
        const char *status = early_err ? early_err : route_game(http, http->buffer, st, &want_log);
        if (want_log)
            respond_log(http);
        else
            respond_game(http, st, attached, hook_calls, status);
    }
    pump_send(http);
}
