#include "cave_ipc.h"
#include "game_flight_tick.h"
#include "gta6_offsets.h"
#include "http.h"
#include "ps5_injector.h"

#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define DATA_DIR  "/data/gta6-flying-cars"
#define LOG_PATH  DATA_DIR "/payload.log"
#define LOCK_PORT 47996
#define PROC_NAME "gta6-fly.elf"

typedef struct {
    char reserved[45];
    char message[3075];
} Notice;

int sceKernelSendNotificationRequest(int, Notice *, size_t, int);

static FILE *g_log_fp = NULL;
static volatile sig_atomic_t g_stop = 0;
static char g_log_buf[3584];
static size_t g_log_len = 0;

static void handle_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void plog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    size_t len = (size_t)n < sizeof(buf) - 1 ? (size_t)n : sizeof(buf) - 1;

    if (g_log_len + len + 1 >= sizeof(g_log_buf)) {
        size_t keep = sizeof(g_log_buf) / 2;
        if (keep < g_log_len) {
            memmove(g_log_buf, g_log_buf + (g_log_len - keep), keep);
            g_log_len = keep;
        } else {
            g_log_len = 0;
        }
    }
    memcpy(g_log_buf + g_log_len, buf, len);
    g_log_len += len;
    g_log_buf[g_log_len++] = '\n';
    g_log_buf[g_log_len] = '\0';

    if (g_log_fp) {
        fprintf(g_log_fp, "%s\n", buf);
        fflush(g_log_fp);
    }
    klog_printf("[gta6-flying-cars] %s\n", buf);
    printf("[gta6-flying-cars] %s\n", buf);
    fflush(stdout);
}

static void announce(const char *fmt, ...)
{
    Notice notice;
    memset(&notice, 0, sizeof(notice));
    char body[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    snprintf(notice.message, sizeof(notice.message), "GTA VI Flying Cars | %s", body);
    plog("NOTIFY: %s", body);
    sceKernelSendNotificationRequest(0, &notice, sizeof(notice), 0);
}

static int acquire_instance_lock(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_len = sizeof(sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(LOCK_PORT);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts = { (time_t)(ms / 1000u), (long)((ms % 1000u) * 1000000u) };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !g_stop)
        ;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, handle_stop);
    signal(SIGINT, handle_stop);

    syscall(SYS_thr_set_name, -1, PROC_NAME);
    ps5_injector_set_log(plog);

    // Replace any older instance cleanly so updated builds can be hot-deployed.
    ps5_injector_terminate_previous(PROC_NAME);

    int lock_fd = acquire_instance_lock();
    for (int retry = 0; lock_fd < 0 && retry < 10; ++retry) {
        sleep_ms(100u);
        lock_fd = acquire_instance_lock();
    }
    if (lock_fd < 0) {
        announce("Already running (port busy).");
        return 0;
    }

    mkdir(DATA_DIR, 0777);
    g_log_fp = fopen(LOG_PATH, "w");
    plog("GTA VI Flying Cars (RIPAZHA v3 XO-safe) starting (fw=0x%08x)", kernel_get_fw_version());

    GameFlightState st;
    game_flight_init(&st);
    st.async_pipeline = true;

    FlightHttp http = FLIGHT_HTTP_CLOSED;
    http.log_ring = g_log_buf;
    if (flight_http_open(&http, 0, FLIGHT_HTTP_PORT))
        plog("HTTP status/tuning/log listening on port %d", FLIGHT_HTTP_PORT);
    else
        plog("HTTP port %d unavailable (errno=%d)", FLIGHT_HTTP_PORT, errno);

    bool notified_waiting = false;
    pid_t failed_pid = -1;
    while (!g_stop && !http.shutdown_requested) {
        Ps5GameSession sess;
        if (!ps5_injector_find_and_attach(&sess)) {
            if (sess.pid > 0 && sess.pid != failed_pid) {
                failed_pid = sess.pid;
                plog("Attach deferred for pid=%d: %s", sess.pid, sess.last_error);
            }
            if (!notified_waiting) {
                announce("Ready (XO-safe). Launch GTA VI story mode.");
                notified_waiting = true;
            }
            for (int i = 0; i < 40 && !g_stop && !http.shutdown_requested; ++i) {
                http.log_ring = g_log_buf;
                http.log_ring_len = g_log_len;
                flight_http_tick_game(&http, &st, false, 0u);
                sleep_ms(25u);
            }
            continue;
        }

        failed_pid = -1;
        notified_waiting = false;
        announce("Attached! L1+R1+Up: Flight | Left: Soft Land | Right: NPC Float");

        uint32_t last_frame_seq = 0;
        uint32_t cmd_seq = 0;
        uint64_t prev_now_us = 0;
        uint64_t last_veh_ptr = 0;
        uint32_t last_veh_handle = 0;
        bool last_veh_excluded = false;
        uint32_t last_in_gameplay = 2u;
        uint32_t seen_toggle_seq = st.toggle_seq;
        uint32_t seen_soft_seq = st.soft_landing_seq;
        uint32_t seen_npc_seq = st.npc_float_seq;
        uint32_t seen_http_seq = st.http_toggle_seq;
        uint32_t seen_cruise_seq = st.cruise_seq;
        FlightShared shared;
        memset(&shared, 0, sizeof(shared));

        while (!g_stop && !http.shutdown_requested && ps5_injector_process_alive(&sess)) {
            if (!ps5_injector_read_shared(&sess, &shared)) {
                sleep_ms(16u);
                continue;
            }

            if (shared.frame_seq != last_frame_seq) {
                last_frame_seq = shared.frame_seq;

                if (shared.in_gameplay != last_in_gameplay) {
                    last_in_gameplay = shared.in_gameplay;
                    uint32_t gsf = 0;
                    if (ps5_injector_read_game_state(&sess, &gsf))
                        plog("in_gameplay=%u (GameStateFlags=0x%08x, on_wheels=%u)",
                             shared.in_gameplay, gsf, st.car.on_wheels ? 1u : 0u);
                }

                float dt = FLIGHT_DT;
                if (prev_now_us != 0u && shared.now_us > prev_now_us) {
                    uint64_t du = shared.now_us - prev_now_us;
                    if (du >= 4000u && du <= 100000u)
                        dt = (float)du * 1e-6f;
                }
                prev_now_us = shared.now_us;

                GameVehicleSnapshot veh;
                memset(&veh, 0, sizeof(veh));
                if (shared.veh_valid) {
                    if (shared.veh_ptr != last_veh_ptr || shared.veh_handle != last_veh_handle) {
                        last_veh_ptr = shared.veh_ptr;
                        last_veh_handle = shared.veh_handle;
                        last_veh_excluded = false;
                        uint64_t vrva = 0;
                        if (ps5_injector_read_veh_vtable_rva(&sess, shared.veh_ptr, &vrva)) {
                            last_veh_excluded = ps5_vehicle_vtable_excluded(vrva);
                            plog("Player vehicle vtbl=+0x%llx (%s)",
                                 (unsigned long long)vrva,
                                 last_veh_excluded ? "boat/aircraft - flight skipped" : "land vehicle");
                        }
                    }
                    if (!last_veh_excluded) {
                        veh.valid = true;
                        veh.ptr = shared.veh_ptr;
                        veh.handle = shared.veh_handle;
                        veh.x = shared.veh_pos[0];
                        veh.y = shared.veh_pos[1];
                        veh.z = shared.veh_pos[2];
                        veh.basis.right   = (Vec3){shared.veh_xform[0], shared.veh_xform[1], shared.veh_xform[2]};
                        veh.basis.forward = (Vec3){shared.veh_xform[4], shared.veh_xform[5], shared.veh_xform[6]};
                        veh.basis.up      = (Vec3){shared.veh_xform[8], shared.veh_xform[9], shared.veh_xform[10]};
                    }
                } else if (shared.in_gameplay) {
                    last_veh_ptr = 0;
                    last_veh_handle = 0;
                    last_veh_excluded = false;
                }

                GameNpcVehicle nearby[16];
                int nearby_count = 0;
                if (st.npc_float && shared.in_gameplay && veh.valid) {
                    nearby_count = ps5_injector_scan_nearby_npcs(
                        &sess, veh.ptr, veh.x, veh.y, veh.z, nearby, 16, 85.0f * 85.0f);
                }

                GameFlightCommand cmd = game_flight_tick(
                    &st, &shared.pad, shared.in_gameplay != 0u, &veh,
                    nearby, nearby_count, dt, shared.now_us);

                if (cmd.apply_flags != 0u)
                    cmd_seq++;
                ps5_injector_write_command(&sess, &cmd, cmd_seq);

                if (st.toggle_seq != seen_toggle_seq) {
                    seen_toggle_seq = st.toggle_seq;
                    announce(st.flight.enabled ? "Flying Cars ON (pull back at speed!)" : "Flying Cars OFF");
                }
                if (st.soft_landing_seq != seen_soft_seq) {
                    seen_soft_seq = st.soft_landing_seq;
                    announce(st.soft_landing ? "Soft-Landing Dampener ON" : "Soft-Landing Dampener OFF");
                }
                if (st.npc_float_seq != seen_npc_seq) {
                    seen_npc_seq = st.npc_float_seq;
                    announce(st.npc_float ? "Bumped NPC Cars Float ON" : "Bumped NPC Cars Float OFF");
                }
                if (st.cruise_seq != seen_cruise_seq) {
                    seen_cruise_seq = st.cruise_seq;
                    if (st.cruise_active)
                        announce("Cruise Control ON (%d km/h, L2 to cancel)",
                                 (int)(st.cruise_speed_mps * 3.6f + 0.5f));
                    else
                        announce("Cruise Control OFF");
                }
                if (st.http_toggle_seq != seen_http_seq) {
                    seen_http_seq = st.http_toggle_seq;
                    if (http.listener >= 0) {
                        flight_http_close(&http);
                        announce("HTTP tuning server OFF");
                    } else if (flight_http_open(&http, 0, FLIGHT_HTTP_PORT)) {
                        announce("HTTP tuning server ON (port %d)", FLIGHT_HTTP_PORT);
                    } else {
                        announce("Could not open HTTP port %d", FLIGHT_HTTP_PORT);
                    }
                }
            }

            http.log_ring = g_log_buf;
            http.log_ring_len = g_log_len;
            flight_http_tick_game(&http, &st, true, shared.hook_calls);
            sleep_ms(4u);
        }

        if (g_stop || http.shutdown_requested)
            ps5_injector_detach(&sess);
        else
            plog("GTA VI exited; returning to standby.");

        Tuning saved_tuning = st.tuning;
        bool saved_soft = st.soft_landing;
        bool saved_npc = st.npc_float;
        game_flight_init(&st);
        st.async_pipeline = true;
        st.tuning = saved_tuning;
        st.soft_landing = saved_soft;
        st.npc_float = saved_npc;
    }

    flight_http_close(&http);
    if (g_log_fp)
        fclose(g_log_fp);
    close(lock_fd);
    return 0;
}
