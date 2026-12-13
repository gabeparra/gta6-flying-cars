#include "ps5_injector.h"
#include "gta6_offsets.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

size_t ps5_find_zero_gap(const uint8_t *buf, size_t buf_len,
                         size_t need_bytes, size_t align, size_t margin_bytes)
{
    if (!buf || need_bytes == 0 || align == 0 || (align & (align - 1u)) != 0)
        return (size_t)-1;

    size_t run_start = 0;
    size_t i = 0;
    while (i < buf_len) {
        if (buf[i] != 0u) {
            i++;
            continue;
        }
        run_start = i;
        while (i < buf_len && buf[i] == 0u)
            i++;
        size_t run_end = i;

        size_t cand = run_start + margin_bytes;
        cand = (cand + align - 1u) & ~(align - 1u);
        if (cand + need_bytes + margin_bytes <= run_end)
            return cand;
    }
    return (size_t)-1;
}

bool ps5_vehicle_vtable_excluded(uint64_t vtbl_rva)
{
    return vtbl_rva == GTA6_VTBL_VEH_BOAT ||
           vtbl_rva == GTA6_VTBL_VEH_HELI ||
           vtbl_rva == GTA6_VTBL_VEH_PLANE;
}

#ifdef __PROSPERO__

#include "game_cave_blob.h"
#include <errno.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>

int sceKernelGetAppInfo(pid_t pid, void *info);

static void (*g_log_fn)(const char *fmt, ...) = NULL;

static void ilog(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_log_fn)
        g_log_fn("%s", buf);
    else
        klog_printf("[gta6-flying-cars] %s\n", buf);
}

void ps5_injector_set_log(void (*log_fn)(const char *fmt, ...))
{
    g_log_fn = log_fn;
}

static void set_err(Ps5GameSession *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->last_error, sizeof(s->last_error), fmt, ap);
    va_end(ap);
    ilog("ERROR: %s", s->last_error);
}

void ps5_injector_terminate_previous(const char *comm_name)
{
    pid_t self = getpid();
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0)
        return;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf)
        return;
    if (sysctl(mib, 4, buf, &sz, NULL, 0) == 0) {
        for (size_t off = 0; off < sz;) {
            struct kinfo_proc *ki = (struct kinfo_proc *)(buf + off);
            if (ki->ki_structsize <= 0)
                break;
            off += (size_t)ki->ki_structsize;
            if (ki->ki_pid <= 1 || ki->ki_pid == self)
                continue;
            if (strcmp(ki->ki_comm, comm_name) != 0)
                continue;
            ilog("Stopping previous instance pid=%d (%s)", ki->ki_pid, ki->ki_comm);
            kill(ki->ki_pid, SIGTERM);
            for (int w = 0; w < 30; ++w) {
                usleep(20000);
                if (kill(ki->ki_pid, 0) != 0 && errno == ESRCH)
                    break;
            }
            if (kill(ki->ki_pid, 0) == 0) {
                kill(ki->ki_pid, SIGKILL);
                usleep(50000);
            }
        }
    }
    free(buf);
}

// Physical memory access via page table walk + kernel direct map (proven in VI-Patch on FW 11-13.60).
static bool init_phys_map(Ps5GameSession *s)
{
    s->cr3 = 0;
    s->dmap = 0;
    intptr_t proc = kernel_get_proc(s->pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP)
        return false;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    uint64_t d[2] = {0, 0};
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof(d)) != 0)
        return false;
    if (d[0] <= d[1] || d[1] == 0)
        return false;
    s->dmap = d[0] - d[1];
    s->cr3 = d[1];
    return true;
}

static uint64_t v2p(const Ps5GameSession *s, uint64_t va, uint64_t *lim)
{
    if (!s->cr3 || !s->dmap)
        return UINT64_MAX;
    uint64_t e = s->cr3 & UINT64_C(0x000ffffffffff000);
    for (int sh = 39; sh >= 12; sh -= 9) {
        e = (uint64_t)kernel_getlong((intptr_t)(s->dmap + e + ((va >> sh) & 0x1ffu) * 8u));
        if (!(e & 1u))
            return UINT64_MAX;
        if ((e & 0x80u) || sh == 12) {
            e &= (UINT64_C(1) << 52) - (UINT64_C(1) << sh);
            e |= va & ((UINT64_C(1) << sh) - 1u);
            if (lim)
                *lim = (e | ((UINT64_C(1) << sh) - 1u)) + 1u;
            return e;
        }
        e &= UINT64_C(0x000ffffffffff000);
    }
    return UINT64_MAX;
}

static bool phys_rw(const Ps5GameSession *s, uint64_t va, void *buf, size_t len, bool wr)
{
    if (!s->cr3 || !s->dmap)
        return false;
    uint8_t *p = (uint8_t *)buf;
    while (len > 0) {
        uint64_t lim = 0;
        uint64_t pa = v2p(s, va, &lim);
        if (pa == UINT64_MAX)
            return false;
        size_t chunk = (size_t)(lim - pa);
        if (chunk > len)
            chunk = len;
        int rc = wr
                     ? kernel_copyin(p, (intptr_t)(s->dmap + pa), chunk)
                     : kernel_copyout((intptr_t)(s->dmap + pa), p, chunk);
        if (rc != 0)
            return false;
        va += chunk;
        p += chunk;
        len -= chunk;
    }
    return true;
}

// Prefer VI-Patch's phys_rw first (never trips XO/RO vm_map faults), fallback to mdbg/kernel_proc.
static bool raw_read(const Ps5GameSession *s, uint64_t addr, void *dst, size_t len)
{
    if (s->pid <= 0 || !addr || !dst || len == 0)
        return false;
    if (phys_rw(s, addr, dst, len, false))
        return true;
    if (mdbg_copyout(s->pid, (intptr_t)addr, dst, len) == 0)
        return true;
    return kernel_proc_copyout(s->pid, (intptr_t)addr, dst, len) == 0;
}

static bool raw_write(const Ps5GameSession *s, uint64_t addr, const void *src, size_t len)
{
    if (s->pid <= 0 || !addr || !src || len == 0)
        return false;
    if (phys_rw(s, addr, (void *)src, len, true))
        return true;
    if (mdbg_copyin(s->pid, src, (intptr_t)addr, len) == 0)
        return true;
    return kernel_proc_copyin(s->pid, src, (intptr_t)addr, len) == 0;
}

static bool title_of_pid(pid_t pid, char out[16])
{
    uint8_t info[0x100];
    memset(info, 0, sizeof(info));
    if (sceKernelGetAppInfo(pid, info) != 0)
        return false;

    // A title ID is four uppercase letters followed by five digits.
    // Keep the first match, even when the buffer contains several IDs.
    size_t letters = 0, digits = 0;
    for (size_t pos = 0; pos < sizeof(info); ++pos) {
        uint8_t ch = info[pos];
        if (ch >= 'A' && ch <= 'Z') {
            letters = digits ? 1 : letters + 1;
            digits = 0;
        } else if (letters >= 4 && ch >= '0' && ch <= '9') {
            if (++digits == 5) {
                memcpy(out, &info[pos - 8], 9);
                out[9] = '\0';
                return true;
            }
        } else {
            letters = digits = 0;
        }
    }
    return false;
}

static bool verify_game_version(const Ps5GameSession *s)
{
    uint64_t table[16];
    memset(table, 0, sizeof(table));
    if (!raw_read(s, s->eboot_base + GTA6_RVA_CHEAT_TABLE, table, sizeof(table)))
        return false;
    bool ok = (table[2] == s->eboot_base + GTA6_RVA_CHEAT_HEAL_REPAIR) &&
              (table[3] == s->eboot_base + GTA6_RVA_CHEAT_WANTED_UP) &&
              (table[4] == s->eboot_base + GTA6_RVA_CHEAT_WANTED_DOWN) &&
              (table[6] == s->eboot_base + GTA6_RVA_CHEAT_WEATHER);
    ilog("CheatTable check pid=%d base=0x%llx -> %s (t[2]=0x%llx t[3]=0x%llx)",
         s->pid, (unsigned long long)s->eboot_base, ok ? "OK (01.002.001)" : "MISMATCH",
         (unsigned long long)table[2], (unsigned long long)table[3]);
    return ok;
}

static bool find_gta_process(Ps5GameSession *s)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0)
        return false;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf)
        return false;
    if (sysctl(mib, 4, buf, &sz, NULL, 0) != 0) {
        free(buf);
        return false;
    }

    bool found = false;
    for (size_t off = 0; off < sz;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)(buf + off);
        if (ki->ki_structsize <= 0)
            break;
        off += (size_t)ki->ki_structsize;
        if (ki->ki_pid <= 1)
            continue;
        if (strncmp(ki->ki_comm, "eboot.bin", 9) != 0)
            continue;

        char tid[16] = {0};
        if (!title_of_pid(ki->ki_pid, tid) || strcmp(tid, GTA6_TITLE_ID) != 0)
            continue;

        uint32_t h = 0;
        uint64_t base = 0;
        if (kernel_dynlib_handle(ki->ki_pid, "eboot.bin", &h) == 0) {
            intptr_t mb = kernel_dynlib_mapbase_addr(ki->ki_pid, h);
            if (mb > 0)
                base = (uint64_t)mb;
        }
        if (!base)
            continue;

        Ps5GameSession probe;
        memset(&probe, 0, sizeof(probe));
        probe.pid = ki->ki_pid;
        probe.eboot_base = base;
        init_phys_map(&probe);
        if (verify_game_version(&probe)) {
            *s = probe;
            found = true;
            break;
        }
    }

    free(buf);
    return found;
}

static uint64_t find_zero_rw_block(const Ps5GameSession *s, size_t need_bytes)
{
    // Safe BSS range below VI-Patch's 0xE7C7xxx state area: 0x0E7C0000..0x0E7C6000.
    // Scan known BSS tail first, then fall back to KERN_PROC_VMMAP.
    uint8_t *probe = (uint8_t *)malloc(need_bytes);
    if (!probe)
        return 0;

    uint64_t bss_hi = s->eboot_base + UINT64_C(0x0E7C6000);
    uint64_t bss_lo = s->eboot_base + UINT64_C(0x0E7B0000);
    for (uint64_t addr = (bss_hi - need_bytes) & ~UINT64_C(0xFF); addr >= bss_lo; addr -= 0x1000u) {
        if (raw_read(s, addr, probe, need_bytes)) {
            bool all_zero = true;
            for (size_t k = 0; k < need_bytes; ++k) {
                if (probe[k] != 0u) {
                    all_zero = false;
                    break;
                }
            }
            if (all_zero) {
                free(probe);
                return addr;
            }
        }
    }

    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, s->pid};
    size_t vm_sz = 0;
    uint64_t found = 0;
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) == 0 && vm_sz > 0) {
        uint8_t *vm_buf = (uint8_t *)malloc(vm_sz);
        if (vm_buf && sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
            const uint64_t img_end = s->eboot_base + GTA6_IMAGE_SIZE;
            for (size_t off = 0; off < vm_sz && !found;) {
                struct kinfo_vmentry *vm = (struct kinfo_vmentry *)(vm_buf + off);
                if (vm->kve_structsize <= 0)
                    break;
                off += (size_t)vm->kve_structsize;
                if (vm->kve_start < s->eboot_base || vm->kve_end > img_end)
                    continue;
                if ((vm->kve_protection & (KVME_PROT_READ | KVME_PROT_WRITE)) !=
                    (KVME_PROT_READ | KVME_PROT_WRITE))
                    continue;
                if (vm->kve_protection & KVME_PROT_EXEC)
                    continue;
                uint64_t limit_end = vm->kve_end;
                if (limit_end > bss_hi)
                    limit_end = bss_hi;
                if (limit_end <= vm->kve_start || (limit_end - vm->kve_start) < need_bytes)
                    continue;
                uint64_t addr = (limit_end - need_bytes) & ~UINT64_C(0xFF);
                for (int tries = 0; tries < 24 && addr >= vm->kve_start; ++tries) {
                    if (raw_read(s, addr, probe, need_bytes)) {
                        bool all_zero = true;
                        for (size_t k = 0; k < need_bytes; ++k) {
                            if (probe[k] != 0u) {
                                all_zero = false;
                                break;
                            }
                        }
                        if (all_zero) {
                            found = addr;
                            break;
                        }
                    }
                    if (addr < need_bytes)
                        break;
                    addr -= need_bytes;
                }
            }
        }
        free(vm_buf);
    }

    free(probe);
    return found;
}

static void reclaim_detached_cave(const Ps5GameSession *s, uint64_t *out_shared)
{
    // If a previous instance detached without zeroing its cave (older build),
    // its FlightShared block (magic=="FLY6", ready==0) is still in the BSS tail.
    // Reclaiming it frees the .text padding slot for clean in-place reuse.
    uint64_t bss_hi = s->eboot_base + UINT64_C(0x0E7C6000);
    uint64_t bss_lo = s->eboot_base + UINT64_C(0x0E7B0000);
    const uint64_t img_end = s->eboot_base + GTA6_IMAGE_SIZE;
    for (uint64_t addr = (bss_hi - sizeof(FlightShared)) & ~UINT64_C(0xFF);
         addr >= bss_lo; addr -= 0x100u) {
        uint32_t hdr[4] = {0, 0, 0, 0};
        if (!raw_read(s, addr, hdr, sizeof(hdr)))
            continue;
        if (hdr[0] != FLIGHT_SHARED_MAGIC || hdr[2] != 0u)
            continue;
        FlightShared old_sh;
        memset(&old_sh, 0, sizeof(old_sh));
        if (!raw_read(s, addr, &old_sh, sizeof(old_sh)))
            continue;
        if (old_sh.magic != FLIGHT_SHARED_MAGIC || old_sh.ready != 0u ||
            old_sh.eboot_base != s->eboot_base)
            continue;
        if (old_sh.cave_addr >= s->eboot_base &&
            old_sh.cave_size > 0u && old_sh.cave_size <= 16384u &&
            old_sh.cave_addr + old_sh.cave_size <= img_end) {
            ilog("Reclaiming detached FLY6 cave @ 0x%llx (%u B) and shared @ 0x%llx",
                 (unsigned long long)old_sh.cave_addr, old_sh.cave_size,
                 (unsigned long long)addr);
            uint8_t *zbuf = (uint8_t *)calloc(1, old_sh.cave_size);
            if (zbuf) {
                raw_write(s, old_sh.cave_addr, zbuf, old_sh.cave_size);
                free(zbuf);
            }
        }
        FlightShared zsh;
        memset(&zsh, 0, sizeof(zsh));
        raw_write(s, addr, &zsh, sizeof(zsh));
        if (out_shared && *out_shared == 0)
            *out_shared = addr;
        break;
    }
}

static uint64_t find_zero_code_cave(const Ps5GameSession *s, size_t need_bytes)
{
    size_t scan_len = (size_t)(GTA6_CAVE_SCAN_END - GTA6_CAVE_SCAN_START);
    uint8_t *buf = (uint8_t *)malloc(scan_len);
    if (buf) {
        if (raw_read(s, s->eboot_base + GTA6_CAVE_SCAN_START, buf, scan_len)) {
            size_t gap = ps5_find_zero_gap(buf, scan_len, need_bytes, 16u, 16u);
            if (gap != (size_t)-1) {
                free(buf);
                return s->eboot_base + GTA6_CAVE_SCAN_START + (uint64_t)gap;
            }
        }
        free(buf);
    }

    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, s->pid};
    size_t vm_sz = 0;
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    uint8_t *vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;

    uint64_t found = 0;
    const uint64_t img_end = s->eboot_base + GTA6_IMAGE_SIZE;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
        for (size_t off = 0; off < vm_sz && !found;) {
            struct kinfo_vmentry *vm = (struct kinfo_vmentry *)(vm_buf + off);
            if (vm->kve_structsize <= 0)
                break;
            off += (size_t)vm->kve_structsize;
            if (vm->kve_start < s->eboot_base || vm->kve_end > img_end)
                continue;
            if ((vm->kve_protection & KVME_PROT_EXEC) == 0)
                continue;
            uint64_t span = vm->kve_end - vm->kve_start;
            size_t tail = span > 65536u ? 65536u : (size_t)span;
            if (tail < need_bytes + 32u)
                continue;
            uint8_t *tbuf = (uint8_t *)malloc(tail);
            if (!tbuf)
                continue;
            uint64_t tstart = vm->kve_end - tail;
            if (raw_read(s, tstart, tbuf, tail)) {
                size_t gap = ps5_find_zero_gap(tbuf, tail, need_bytes, 16u, 16u);
                if (gap != (size_t)-1)
                    found = tstart + (uint64_t)gap;
            }
            free(tbuf);
        }
    }
    free(vm_buf);
    return found;
}

static uint64_t resolve_target_proc_time(pid_t pid)
{
    static const char *const libs[] = {
        "libkernel_web.sprx", "libkernel.sprx", "libkernel_sys.sprx"
    };
    for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); ++i) {
        uint32_t h = 0;
        if (kernel_dynlib_handle(pid, libs[i], &h) == 0) {
            intptr_t fn = kernel_dynlib_dlsym(pid, h, "sceKernelGetProcessTime");
            if (fn > 0)
                return (uint64_t)fn;
        }
    }
    return 0;
}

bool ps5_injector_find_and_attach(Ps5GameSession *s)
{
    memset(s, 0, sizeof(*s));
    s->pid = -1;

    if (!find_gta_process(s)) {
        snprintf(s->last_error, sizeof(s->last_error),
                 "Waiting for GTA VI (%s %s).", GTA6_TITLE_ID, GTA6_VERSION_STR);
        return false;
    }

    // Ensure GOT_scePadReadState has been resolved by the PS5 loader before hooking.
    uint64_t got_slot = s->eboot_base + GTA6_GOT_SCE_PAD_READ_STATE;
    uint64_t cur_got = 0;
    if (!raw_read(s, got_slot, &cur_got, sizeof(cur_got)) || cur_got < UINT64_C(0x100000)) {
        set_err(s, "GOT_scePadReadState not ready yet (0x%llx).", (unsigned long long)cur_got);
        return false;
    }

    ilog("Found GTA VI pid=%d eboot=0x%llx cr3=0x%llx got_pad=0x%llx",
         s->pid, (unsigned long long)s->eboot_base,
         (unsigned long long)s->cr3, (unsigned long long)cur_got);

    uint64_t cave_addr = 0;
    uint64_t shared_addr = 0;
    uint64_t orig_pad = cur_got;

    // Detect clean re-injection if GOT_scePadReadState already points into our XO cave.
    if (cur_got >= s->eboot_base && cur_got < s->eboot_base + GTA6_IMAGE_SIZE) {
        uint64_t prev_cave = cur_got - GAME_CAVE_PAD_HOOK_OFF;
        uint64_t prev_shared_addr = 0;
        if (raw_read(s, prev_cave + GAME_CAVE_SHARED_IMM_OFF, &prev_shared_addr, sizeof(prev_shared_addr)) &&
            prev_shared_addr >= s->eboot_base && prev_shared_addr < s->eboot_base + GTA6_IMAGE_SIZE) {
            FlightShared prev_shared;
            memset(&prev_shared, 0, sizeof(prev_shared));
            if (raw_read(s, prev_shared_addr, &prev_shared, sizeof(prev_shared)) &&
                prev_shared.magic == FLIGHT_SHARED_MAGIC &&
                prev_shared.orig_pad_read_state != 0 &&
                prev_shared.orig_pad_read_state != cur_got) {
                ilog("Detected existing FLY6 cave @ 0x%llx; unhooking cleanly.",
                     (unsigned long long)prev_cave);
                uint32_t zero = 0;
                raw_write(s, prev_shared_addr + offsetof(FlightShared, ready), &zero, sizeof(zero));
                raw_write(s, got_slot, &prev_shared.orig_pad_read_state, sizeof(uint64_t));
                usleep(50000);
                orig_pad = prev_shared.orig_pad_read_state;
                if (prev_shared.cave_size >= GAME_CAVE_BLOB_SIZE)
                    cave_addr = prev_cave;
                shared_addr = prev_shared_addr;
            }
        }
    }

    if (!cave_addr) {
        reclaim_detached_cave(s, &shared_addr);
        cave_addr = find_zero_code_cave(s, GAME_CAVE_BLOB_SIZE);
        if (!cave_addr) {
            set_err(s, "No free %u-byte zero code cave found in eboot.bin.", GAME_CAVE_BLOB_SIZE);
            return false;
        }
    }
    if (!shared_addr) {
        shared_addr = find_zero_rw_block(s, sizeof(FlightShared));
        if (!shared_addr) {
            set_err(s, "No free %zu-byte RW block found in eboot.bin.", sizeof(FlightShared));
            return false;
        }
    }

    uint64_t fn_time = resolve_target_proc_time(s->pid);
    ilog("Installing XO cave @ 0x%llx (%u B), shared @ 0x%llx (%zu B), origPad=0x%llx, fnTime=0x%llx",
         (unsigned long long)cave_addr, GAME_CAVE_BLOB_SIZE,
         (unsigned long long)shared_addr, sizeof(FlightShared),
         (unsigned long long)orig_pad, (unsigned long long)fn_time);

    // 1. Write FlightShared in eboot RW memory FIRST (with ready=1, float constants, origPad).
    FlightShared init_shared;
    memset(&init_shared, 0, sizeof(init_shared));
    init_shared.magic = FLIGHT_SHARED_MAGIC;
    init_shared.version = FLIGHT_CAVE_VERSION;
    init_shared.ready = 1u;
    init_shared.cave_size = GAME_CAVE_BLOB_SIZE;
    init_shared.cave_addr = cave_addr;
    init_shared.eboot_base = s->eboot_base;
    init_shared.orig_pad_read_state = orig_pad;
    init_shared.fn_get_process_time = fn_time;
    init_shared.c_32 = 32.0f;
    init_shared.c_inv32 = 0.03125f;
    init_shared.c_9 = 9.0f;
    init_shared.c_zero = 0.0f;
    init_shared.primary_pad_handle = -1;

    if (!raw_write(s, shared_addr, &init_shared, sizeof(init_shared))) {
        set_err(s, "Failed writing FlightShared at 0x%llx.", (unsigned long long)shared_addr);
        return false;
    }

    // 2. Patch the 64-bit shared_addr immediate inside the XO-safe cave blob and write it via phys_rw.
    uint8_t *blob = (uint8_t *)malloc(GAME_CAVE_BLOB_SIZE);
    if (!blob) {
        set_err(s, "Out of memory preparing cave image.");
        return false;
    }
    memcpy(blob, kGameCaveBlob, GAME_CAVE_BLOB_SIZE);
    uint64_t expected_sentinel = FLIGHT_SHARED_SENTINEL;
    if (memcmp(blob + GAME_CAVE_SHARED_IMM_OFF, &expected_sentinel, sizeof(expected_sentinel)) != 0) {
        free(blob);
        set_err(s, "Internal error: cave sentinel mismatch.");
        return false;
    }
    memcpy(blob + GAME_CAVE_SHARED_IMM_OFF, &shared_addr, sizeof(shared_addr));

    if (!raw_write(s, cave_addr, blob, GAME_CAVE_BLOB_SIZE)) {
        free(blob);
        set_err(s, "Failed writing XO cave blob to 0x%llx.", (unsigned long long)cave_addr);
        return false;
    }

    uint8_t *verify = (uint8_t *)malloc(GAME_CAVE_BLOB_SIZE);
    bool match = verify && raw_read(s, cave_addr, verify, GAME_CAVE_BLOB_SIZE) &&
                 memcmp(verify, blob, GAME_CAVE_BLOB_SIZE) == 0;
    free(verify);
    free(blob);
    if (!match) {
        set_err(s, "XO cave read-back verification failed at 0x%llx.", (unsigned long long)cave_addr);
        return false;
    }

    // 3. Atomically redirect GOT_scePadReadState to cave_addr + GAME_CAVE_PAD_HOOK_OFF.
    uint64_t hook_addr = cave_addr + GAME_CAVE_PAD_HOOK_OFF;
    if (!raw_write(s, got_slot, &hook_addr, sizeof(hook_addr))) {
        set_err(s, "Failed patching GOT_scePadReadState at 0x%llx.", (unsigned long long)got_slot);
        return false;
    }
    uint64_t got_chk = 0;
    if (!raw_read(s, got_slot, &got_chk, sizeof(got_chk)) || got_chk != hook_addr) {
        set_err(s, "GOT_scePadReadState verify failed (got 0x%llx, expected 0x%llx).",
                (unsigned long long)got_chk, (unsigned long long)hook_addr);
        return false;
    }

    s->cave_addr = cave_addr;
    s->shared_addr = shared_addr;
    s->orig_pad_read_state = orig_pad;
    s->attached = true;
    ilog("Attached cleanly (XO-safe)! GOT_scePadReadState -> 0x%llx", (unsigned long long)hook_addr);
    return true;
}

void ps5_injector_detach(Ps5GameSession *s)
{
    if (!s || !s->attached)
        return;
    if (ps5_injector_process_alive(s)) {
        uint32_t zero = 0;
        raw_write(s, s->shared_addr + offsetof(FlightShared, ready), &zero, sizeof(zero));
        uint64_t got_slot = s->eboot_base + GTA6_GOT_SCE_PAD_READ_STATE;
        raw_write(s, got_slot, &s->orig_pad_read_state, sizeof(uint64_t));
        usleep(100000);
        // Zero out our cave and shared RW block so hot-deploys reuse the exact same slot.
        uint8_t *zbuf = (uint8_t *)calloc(1, GAME_CAVE_BLOB_SIZE);
        if (zbuf) {
            if (s->cave_addr)
                raw_write(s, s->cave_addr, zbuf, GAME_CAVE_BLOB_SIZE);
            free(zbuf);
        }
        FlightShared zshared;
        memset(&zshared, 0, sizeof(zshared));
        if (s->shared_addr)
            raw_write(s, s->shared_addr, &zshared, sizeof(zshared));
        ilog("Restored GOT_scePadReadState -> 0x%llx", (unsigned long long)s->orig_pad_read_state);
    }
    s->attached = false;
}

bool ps5_injector_process_alive(const Ps5GameSession *s)
{
    if (!s || s->pid <= 0)
        return false;
    return kill(s->pid, 0) == 0 || errno == EPERM;
}

bool ps5_injector_read_shared(const Ps5GameSession *s, FlightShared *out)
{
    if (!s || !s->attached || !out)
        return false;
    return raw_read(s, s->shared_addr, out, sizeof(*out));
}

bool ps5_injector_read_veh_vtable_rva(const Ps5GameSession *s, uint64_t veh_ptr, uint64_t *out_rva)
{
    if (!s || !s->attached || !veh_ptr || !out_rva)
        return false;
    uint64_t vtbl = 0;
    if (!raw_read(s, veh_ptr, &vtbl, sizeof(vtbl)))
        return false;
    if (vtbl < s->eboot_base || vtbl >= s->eboot_base + GTA6_IMAGE_SIZE)
        return false;
    *out_rva = vtbl - s->eboot_base;
    return true;
}

bool ps5_injector_read_game_state(const Ps5GameSession *s, uint32_t *out_flags)
{
    if (!s || !s->attached || !out_flags)
        return false;
    return raw_read(s, s->eboot_base + GTA6_RVA_GAME_STATE_FLAGS, out_flags, sizeof(*out_flags));
}

bool ps5_injector_write_command(const Ps5GameSession *s,
                                const GameFlightCommand *cmd,
                                uint32_t next_cmd_seq)
{
    if (!s || !s->attached || !cmd)
        return false;

    uint32_t mask = cmd->pad_block_mask;
    if (!raw_write(s, s->shared_addr + offsetof(FlightShared, pad_block_mask), &mask, sizeof(mask)))
        return false;

    if (cmd->apply_flags == 0u)
        return true;

    CaveCmdBlock payload;
    memset(&payload, 0, sizeof(payload));
    payload.flags = cmd->apply_flags;
    payload.veh_handle = cmd->veh_handle;
    payload.veh_ptr = cmd->veh_ptr;
    memcpy(payload.xform, cmd->xform, sizeof(payload.xform));
    payload.z_nudge = cmd->z_nudge;
    memcpy(payload.vel, cmd->vel, sizeof(payload.vel));
    payload.npc_count = cmd->npc_count;
    memcpy(payload.npcs, cmd->npcs, sizeof(payload.npcs));

    if (!raw_write(s, s->shared_addr + offsetof(FlightShared, cmd), &payload, sizeof(payload)))
        return false;
    return raw_write(s, s->shared_addr + offsetof(FlightShared, cmd_seq), &next_cmd_seq, sizeof(next_cmd_seq));
}

int ps5_injector_scan_nearby_npcs(const Ps5GameSession *s,
                                  uint64_t skip_veh_ptr,
                                  float ref_x, float ref_y, float ref_z,
                                  GameNpcVehicle *out, int cap_out,
                                  float max_dist_sq)
{
    if (!s || !s->attached || !out || cap_out <= 0)
        return 0;

    uint64_t pool_ptr = 0;
    if (!raw_read(s, s->eboot_base + GTA6_RVA_VEHICLE_POOL_PTR, &pool_ptr, sizeof(pool_ptr)) || !pool_ptr)
        return 0;

    uint8_t pool_hdr[0x30];
    if (!raw_read(s, pool_ptr, pool_hdr, sizeof(pool_hdr)))
        return 0;

    uint64_t base = 0;
    uint32_t stride = 0, cap = 0, active_mask = 0;
    uint64_t flags_ptr = 0;
    memcpy(&base, pool_hdr + GTA6_POOL_BASE_OFF, 8);
    memcpy(&stride, pool_hdr + GTA6_POOL_STRIDE_OFF, 4);
    memcpy(&cap, pool_hdr + GTA6_POOL_CAP_OFF, 4);
    memcpy(&flags_ptr, pool_hdr + GTA6_POOL_FLAGS_OFF, 8);
    memcpy(&active_mask, pool_hdr + GTA6_POOL_ACTIVE_MASK_OFF, 4);
    if (!base || !stride || !flags_ptr || cap == 0 || cap > 2048u)
        return 0;

    uint32_t flags[2048];
    if (!raw_read(s, flags_ptr, flags, (size_t)cap * sizeof(uint32_t)))
        return 0;

    int found = 0;
    for (uint32_t i = 0; i < cap && found < cap_out; ++i) {
        if (((~flags[i]) & active_mask) != 0u)
            continue;
        uint64_t ent = base + (uint64_t)i * stride;
        if (ent == skip_veh_ptr)
            continue;
        uint64_t vtbl_rva = 0;
        if (ps5_injector_read_veh_vtable_rva(s, ent, &vtbl_rva) &&
            ps5_vehicle_vtable_excluded(vtbl_rva))
            continue;
        uint8_t tail[0x30];
        if (!raw_read(s, ent + 0x70u, tail, sizeof(tail)))
            continue;
        float lx, ly, lz;
        int16_t sx, sy;
        uint32_t h;
        memcpy(&lx, tail + 0x00, 4);
        memcpy(&ly, tail + 0x04, 4);
        memcpy(&lz, tail + 0x08, 4);
        memcpy(&sx, tail + 0x0C, 2);
        memcpy(&sy, tail + 0x0E, 2);
        memcpy(&h,  tail + 0x2C, 4);
        float vx = (float)sx * 32.0f + lx;
        float vy = (float)sy * 32.0f + ly;
        float vz = lz;
        float dx = vx - ref_x, dy = vy - ref_y, dz = vz - ref_z;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= max_dist_sq) {
            out[found].ptr = ent;
            out[found].handle = h;
            out[found].x = vx;
            out[found].y = vy;
            out[found].z = vz;
            out[found].dist_sq = d2;
            found++;
        }
    }
    return found;
}

#endif
