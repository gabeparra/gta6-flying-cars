#include "http.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr); exit(1); \
} } while (0)

static int connect_client(FlightHttp *http)
{
    struct sockaddr_in endpoint;
    socklen_t n = sizeof(endpoint);
    CHECK(getsockname(http->listener, (struct sockaddr *)&endpoint, &n) == 0);
    CHECK(ntohl(endpoint.sin_addr.s_addr) == INADDR_LOOPBACK && endpoint.sin_port != 0);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct timeval timeout = {.tv_sec = 2};
    CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    CHECK(connect(fd, (struct sockaddr *)&endpoint, sizeof(endpoint)) == 0);
    return fd;
}

static void verify_reply(int fd, const char *status, const char *fragment)
{
    char response[2048];
    size_t used = 0;
    ssize_t n;
    do {
        n = recv(fd, response + used, sizeof(response) - used - 1, 0);
        CHECK(n >= 0);
        used += (size_t)n;
        CHECK(used < sizeof(response) - 1);
    } while (n > 0);
    response[used] = '\0';
    CHECK(!strncmp(response, status, strlen(status)));
    char *body = strstr(response, "\r\n\r\n");
    char *length = strstr(response, "Content-Length: ");
    CHECK(body && length && strstr(body + 4, fragment));
    CHECK(strtoul(length + strlen("Content-Length: "), NULL, 10) == strlen(body + 4));
    close(fd);
}

static void exchange(FlightHttp *http, Runway *w, const char *request,
                     const char *status, const char *body)
{
    int fd = connect_client(http);
    CHECK(send(fd, request, strlen(request), 0) == (ssize_t)strlen(request));
    flight_http_tick(http, w);
    verify_reply(fd, status, body);
}

int main(void)
{
    FlightHttp http = FLIGHT_HTTP_CLOSED;
    Runway world = runway_init();
    flight_http_tick(&http, &world);
    CHECK(flight_http_open(&http, INADDR_LOOPBACK, 0));
    exchange(&http, &world, "GET /status HTTP/1.1\r\nHost: localhost\r\n\r\n",
             "HTTP/1.1 200", "\"source\":\"standalone-runway\"");

    int fd = connect_client(&http);
    const char *first = "PUT /tuning/lift/1.20 HTTP/1.1\r\n";
    CHECK(send(fd, first, strlen(first), 0) == (ssize_t)strlen(first));
    flight_http_tick(&http, &world);
    CHECK(world.tuning.lift == 1); // incomplete headers cannot commit
    for (int i = 0; i < 5; ++i) {
        runway_tick(&world, (Controls){.throttle = 1});
        flight_http_tick(&http, &world);
    }
    CHECK(world.position.y > 0);
    CHECK(send(fd, "\r\n", 2, 0) == 2);
    flight_http_tick(&http, &world);
    verify_reply(fd, "HTTP/1.1 200", "\"lift\":1.2000");
    CHECK(world.tuning.lift == 1.2f);
    exchange(&http, &world, "PUT /tuning/thrust/2 HTTP/1.0\r\n\r\n", "HTTP/1.1 200", "\"thrust\":2.0000");
    exchange(&http, &world, "PUT /tuning/drag/0.25 HTTP/1.1\r\n\r\n", "HTTP/1.1 200", "\"drag\":0.2500");

    const char *invalid[] = {"NaN", "-inf", "2.0001", "0.24", "1extra", "", "0", "1/2"};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        char request[128];
        snprintf(request, sizeof(request), "PUT /tuning/lift/%s HTTP/1.1\r\n\r\n", invalid[i]);
        exchange(&http, &world, request, "HTTP/1.1 400", "Bad Request");
        CHECK(world.tuning.lift == 1.2f && world.tuning.thrust == 2 && world.tuning.drag == 0.25f);
    }
    exchange(&http, &world, "GET /tuning/lift/1 HTTP/1.1\r\n\r\n", "HTTP/1.1 404", "Not Found");
    exchange(&http, &world, "PUT /tuning/color/1 HTTP/1.1\r\n\r\n", "HTTP/1.1 404", "Not Found");
    exchange(&http, &world, "PUT /tuning/lift/1\r\n\r\n", "HTTP/1.1 400", "Bad Request");
    char huge[sizeof(http.buffer)];
    memset(huge, 'x', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    exchange(&http, &world, huge, "HTTP/1.1 431", "Too Large");

    fd = connect_client(&http);
    CHECK(send(fd, first, strlen(first), 0) == (ssize_t)strlen(first));
    for (int i = 0; i <= 2 * FLIGHT_HZ; ++i)
        flight_http_tick(&http, &world);
    char byte;
    CHECK(recv(fd, &byte, 1, 0) == 0 && http.client == -1);
    close(fd);
    fd = connect_client(&http);
    close(fd);
    flight_http_tick(&http, &world);
    exchange(&http, &world, "GET /status HTTP/1.1\r\n\r\n", "HTTP/1.1 200", "\"lift\":1.2000");
    flight_http_close(&http);
    CHECK(http.client == -1 && http.listener == -1);
    CHECK(flight_http_open(&http, INADDR_LOOPBACK, 0));
    flight_http_close(&http);
    puts("PASS: loopback HTTP status, live tuning, partial requests, errors, timeout and restart.");
    return 0;
}
