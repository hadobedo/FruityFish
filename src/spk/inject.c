// inject.c - start an ELF payload as a new thread inside a running process (here: SceShellUI).
// The ptrace helpers and the ELF loading / payload-args code are from John Törnblom's ps5-payload-elfldr
// (pt.c, elfldr.c; Copyright (C) 2024 John Törnblom, GPL-3.0-or-later), trimmed. Changes: no privilege changes
// in the target, and the entry point runs on a new thread (pthread_create through a 13-byte stub ending in int3)
// instead of hijacking the process's main thread.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The target is stopped only while attached (well under a second). The stopped thread's registers are saved
// after the attach stop (a clean user-mode state: an interrupted syscall is already set up to restart) and put
// back before detaching. Nothing is single-stepped and no fault is used to end a call.
#include <elf.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <machine/reg.h>
#include <ps5/kernel.h>
#include "inject.h"

#ifndef IPV6_2292PKTOPTIONS
#define IPV6_2292PKTOPTIONS 25
#endif
#define TRUNC_PG(x) ((x) & ~(PAGE_SIZE - 1))
#define ROUND_PG(x) TRUNC_PG((x) + (PAGE_SIZE - 1))
#define PFLAGS(x)   ((((x) & PF_R) ? PROT_READ : 0) | (((x) & PF_W) ? PROT_WRITE : 0) | (((x) & PF_X) ? PROT_EXEC : 0))

static void (*L)(const char *fmt, ...);
static lwpid_t g_tid;                  // the thread we borrow: the one the attach stop reported

// ---- ptrace (elfldr pt.c) ----
static int g_dbg;                      // 1 while inj_run holds the debugger authid for the whole injection
static int sys_ptrace(int req, pid_t pid, caddr_t addr, int data) {
    if (g_dbg) return (int)syscall(SYS_ptrace, req, pid, addr, data);
    pid_t me = getpid();
    uint64_t authid = kernel_get_ucred_authid(me);
    if (!authid || kernel_set_ucred_authid(me, 0x4800000000010003l)) return -1;   // the debugger's authid, only around the call
    int ret = (int)syscall(SYS_ptrace, req, pid, addr, data);
    int e = errno;
    kernel_set_ucred_authid(me, authid);
    errno = e;
    return ret;
}
static intptr_t pt_resolve(pid_t pid, const char *nid) {
    intptr_t a = kernel_dynlib_resolve(pid, 0x1, nid);
    return a ? a : kernel_dynlib_resolve(pid, 0x2001, nid);
}
// by thread id: with the process id, the kernel picks whichever thread reported the last stop (another thread can
// report one while ours runs: a ShellUI crash, 2026-12-09)
static int pt_getregs(pid_t pid, struct reg *r) { (void)pid; return sys_ptrace(PT_GETREGS, g_tid, (caddr_t)r, 0); }
static int pt_setregs(pid_t pid, const struct reg *r) { (void)pid; return sys_ptrace(PT_SETREGS, g_tid, (caddr_t)r, 0); }
// the thread that reported the last stop
static lwpid_t stopped_lwp(pid_t pid) {
    struct ptrace_lwpinfo li;
    memset(&li, 0, sizeof li);
    return sys_ptrace(PT_LWPINFO, pid, (caddr_t)&li, sizeof li) ? -1 : li.pl_lwpid;
}
// wait for a stop, at most ms; 0 = stopped (status in *st)
static int wait_stop(pid_t pid, int *st, int ms) {
    for (int t = 0; t < ms; t++) {
        pid_t r = waitpid(pid, st, WNOHANG);
        if (r == pid) return WIFSTOPPED(*st) ? 0 : -1;
        if (r < 0) return -1;
        usleep(1000);
    }
    return -1;
}
static int pt_copyin(pid_t pid, const void *buf, intptr_t addr, size_t len) {
    struct ptrace_io_desc iod = { .piod_op = PIOD_WRITE_D, .piod_offs = (void *)addr, .piod_addr = (void *)buf, .piod_len = len };
    return sys_ptrace(PT_IO, pid, (caddr_t)&iod, 0);
}
static int pt_setint(pid_t pid, intptr_t a, int v) { return pt_copyin(pid, &v, a, sizeof v); }
static int pt_setlong(pid_t pid, intptr_t a, long v) { return pt_copyin(pid, &v, a, sizeof v); }
static int pt_getint(pid_t pid, intptr_t a) {
    int v = 0;
    struct ptrace_io_desc iod = { .piod_op = PIOD_READ_D, .piod_offs = (void *)a, .piod_addr = &v, .piod_len = sizeof v };
    sys_ptrace(PT_IO, pid, (caddr_t)&iod, 0);
    return v;
}

// a short call in the target: rip -> addr, single-step until it returns (elfldr's pt_call / pt_syscall)
static long pt_run(pid_t pid, intptr_t rip, long rax, const long a[6], int is_syscall) {
    struct reg j, b;
    if (pt_getregs(pid, &b)) return -1;
    memcpy(&j, &b, sizeof j);
    j.r_rip = rip; j.r_rax = rax;
    j.r_rdi = a[0]; j.r_rsi = a[1]; j.r_rdx = a[2];
    if (is_syscall) j.r_r10 = a[3]; else j.r_rcx = a[3];
    j.r_r8 = a[4]; j.r_r9 = a[5];
    if (pt_setregs(pid, &j)) return -1;
    for (int n = 0; j.r_rsp <= b.r_rsp; n++) {
        int st = 0;
        // a single step always stops again: wait for it directly (polling cost >= 1 ms a step: ShellUI near-frozen ~10 s)
        if (n > 200000 || sys_ptrace(PT_STEP, g_tid, (caddr_t)1, 0) || waitpid(pid, &st, 0) != pid || !WIFSTOPPED(st)) { pt_setregs(pid, &b); return -1; }
        if (stopped_lwp(pid) != g_tid) { n--; continue; }   // another thread's stop: ours hasn't moved
        if (pt_getregs(pid, &j)) { pt_setregs(pid, &b); return -1; }
    }
    if (pt_setregs(pid, &b)) return -1;
    return j.r_rax;
}
static long pt_syscall(pid_t pid, int no, long a0, long a1, long a2, long a3, long a4, long a5) {
    intptr_t getpid_fn = pt_resolve(pid, "HoLVWNanBBc");   // getpid: its syscall instruction at +0xa
    long a[6] = { a0, a1, a2, a3, a4, a5 };
    return getpid_fn ? pt_run(pid, getpid_fn + 0xa, no, a, 1) : -1;
}
static long pt_call(pid_t pid, intptr_t fn, long a0) { long a[6] = { a0 }; return pt_run(pid, fn, 0, a, 0); }
static intptr_t pt_mmap(pid_t pid, intptr_t addr, size_t len, int prot, int flags) {
    return pt_syscall(pid, SYS_mmap, addr, (long)len, prot, flags, -1, 0);
}

// ---- ELF loading (elfldr.c elfldr_load) ----
static intptr_t load(pid_t pid, const uint8_t *elf) {
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)elf;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)(elf + eh->e_phoff);
    const Elf64_Shdr *sh = (const Elf64_Shdr *)(elf + eh->e_shoff);
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_type != ET_DYN) { L("spk: not a PIE ELF"); return 0; }
    size_t lo = (size_t)-1, hi = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (hi < ph[i].p_vaddr + ph[i].p_memsz) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    size_t size = ROUND_PG(hi) - TRUNC_PG(lo);
    uint8_t *mirror = calloc(1, size);
    if (!mirror) return 0;
    intptr_t base = pt_mmap(pid, 0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS);
    if (base == -1 || base == 0) { L("spk: mmap in the target failed"); free(mirror); return 0; }
    for (int i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD && ph[i].p_memsz && ph[i].p_filesz) memcpy(mirror + ph[i].p_vaddr, elf + ph[i].p_offset, ph[i].p_filesz);
    for (int i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_RELA) continue;
        const Elf64_Rela *r = (const Elf64_Rela *)(elf + sh[i].sh_offset);
        for (size_t j = 0; j < sh[i].sh_size / sizeof *r; j++)
            if ((r[j].r_info & 0xffffffffl) == R_X86_64_RELATIVE) *(intptr_t *)(mirror + r[j].r_offset) = base + r[j].r_addend;
    }
    int err = pt_copyin(pid, mirror, base, size) != 0;
    free(mirror);
    for (int i = 0; i < eh->e_phnum && !err; i++) {
        if (ph[i].p_type != PT_LOAD || !ph[i].p_memsz) continue;
        if (ph[i].p_flags & PF_X) err = kernel_mprotect(pid, base + ph[i].p_vaddr, ROUND_PG(ph[i].p_memsz), PFLAGS(ph[i].p_flags)) != 0;
        else err = pt_syscall(pid, SYS_mprotect, base + ph[i].p_vaddr, ROUND_PG(ph[i].p_memsz), PFLAGS(ph[i].p_flags), 0, 0, 0) != 0;
    }
    if (!err) err = pt_syscall(pid, SYS_msync, base, (long)size, MS_SYNC, 0, 0, 0) != 0;
    if (err) { L("spk: loading into the target failed"); pt_syscall(pid, SYS_munmap, base, (long)size, 0, 0, 0, 0); return 0; }
    return base + eh->e_entry;
}

// ---- payload args: the kernel r/w the SDK's start-up code expects (elfldr.c elfldr_payload_args) ----
static intptr_t payload_args(pid_t pid) {
    intptr_t buf = pt_mmap(pid, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE);
    if (buf == -1 || !buf) return 0;
    int master = (int)pt_syscall(pid, SYS_socket, AF_INET6, SOCK_DGRAM, IPPROTO_UDP, 0, 0, 0);
    if (master < 0) return 0;
    pt_setint(pid, buf + 0x00, 20); pt_setint(pid, buf + 0x04, IPPROTO_IPV6); pt_setint(pid, buf + 0x08, IPV6_TCLASS);
    pt_setint(pid, buf + 0x0c, 0); pt_setint(pid, buf + 0x10, 0); pt_setint(pid, buf + 0x14, 0);
    if (pt_syscall(pid, SYS_setsockopt, master, IPPROTO_IPV6, IPV6_2292PKTOPTIONS, buf, 24, 0)) return 0;
    int victim = (int)pt_syscall(pid, SYS_socket, AF_INET6, SOCK_DGRAM, IPPROTO_UDP, 0, 0, 0);
    if (victim < 0) return 0;
    for (int o = 0; o < 0x14; o += 4) pt_setint(pid, buf + o, 0);
    if (pt_syscall(pid, SYS_setsockopt, victim, IPPROTO_IPV6, IPV6_PKTINFO, buf, 20, 0)) return 0;
    if (kernel_overlap_sockets(pid, master, victim)) return 0;
    if (pt_call(pid, pt_resolve(pid, "-Jp7F+pXxNg"), buf)) return 0;   // pipe(buf)
    int p0 = pt_getint(pid, buf), p1 = pt_getint(pid, buf + 4);
    intptr_t args = buf, rwpipe = buf + 0x100, rwpair = buf + 0x200, out = buf + 0x300;
    pt_setlong(pid, args + 0x00, pt_resolve(pid, "HoLVWNanBBc"));
    pt_setlong(pid, args + 0x08, rwpipe);
    pt_setlong(pid, args + 0x10, rwpair);
    pt_setlong(pid, args + 0x18, kernel_get_proc_file(pid, p0));
    pt_setlong(pid, args + 0x20, KERNEL_ADDRESS_DATA_BASE);
    pt_setlong(pid, args + 0x28, out);
    pt_setint(pid, rwpipe, p0); pt_setint(pid, rwpipe + 4, p1);
    pt_setint(pid, rwpair, master); pt_setint(pid, rwpair + 4, victim);
    pt_setint(pid, out, 0);
    return args;
}

// ---- a new thread in the target: pthread_create(&t, NULL, entry, args), single-stepped like every other call ----
// (Not PT_CONTINUE: letting the whole process run with a borrowed thread's registers changed crashed ShellUI twice,
// 2026-12-09. Single-stepping is what elfldr uses and what the mmap / socket / pipe calls above already do.)
static int start_thread(pid_t pid, intptr_t entry, intptr_t args) {
    intptr_t create = pt_resolve(pid, "OxhIB8LB-PQ");                  // pthread_create
    if (!create) { L("spk: pthread_create not found in the target"); return -1; }
    intptr_t page = pt_mmap(pid, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE);
    if (page == -1 || !page) return -1;
    long a[6] = { page, 0, entry, args, 0, 0 };
    long rc = pt_run(pid, create, 0, a, 0);
    if (rc) { L("spk: pthread_create in the target: %ld", rc); return -1; }
    return 0;
}

pid_t inj_find(const char *comm) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
    sz += 16 * sizeof(struct kinfo_proc);
    uint8_t *buf = malloc(sz);
    pid_t found = -1;
    if (buf && !sysctl(mib, 4, buf, &sz, NULL, 0))
        for (uint8_t *p = buf; p + sizeof(struct kinfo_proc) <= buf + sz; ) {
            struct kinfo_proc *k = (struct kinfo_proc *)p;
            if (k->ki_structsize <= 0) break;
            p += k->ki_structsize;
            if (k->ki_pid > 0 && !strcmp(k->ki_comm, comm)) { found = k->ki_pid; break; }
        }
    free(buf);
    return found;
}

void kwrap_lock(void);
void kwrap_unlock(void);

int inj_run(pid_t pid, const uint8_t *elf, void (*log)(const char *fmt, ...)) {
    L = log;
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    kwrap_lock();                       // the kernel r/w primitive is not thread-safe: hold it for the whole injection
    int rc = -1;
    // The debugger authid for the whole injection, not swapped around each ptrace call: thousands of single steps
    // at 4 kernel writes each kept ShellUI near-frozen for 10-15 s (2026-12-09, a Moonlight stream dropped).
    uint64_t my_authid = kernel_get_ucred_authid(getpid());
    if (!my_authid || kernel_set_ucred_authid(getpid(), 0x4800000000010003l)) { L("spk: could not take the debugger authid"); goto out; }
    g_dbg = 1;
    if (sys_ptrace(PT_ATTACH, pid, 0, 0) == -1) { L("spk: attach to %d failed (%d)", (int)pid, errno); goto out; }
    int st0 = 0;
    if (wait_stop(pid, &st0, 3000) || (g_tid = stopped_lwp(pid)) <= 0) { L("spk: no attach stop"); sys_ptrace(PT_DETACH, pid, 0, 0); goto out; }
    L("spk: attached, borrowing thread %d", (int)g_tid);
    intptr_t entry = load(pid, elf), args = entry ? payload_args(pid) : 0;
    if (!args) L("spk: preparing the target failed");
    else rc = start_thread(pid, entry, args);
    if (sys_ptrace(PT_DETACH, pid, 0, 0) == -1) L("spk: detach failed (%d)", errno);
out:
    if (g_dbg) { g_dbg = 0; kernel_set_ucred_authid(getpid(), my_authid); }   // every path, including the failed ones
    kwrap_unlock();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    L("spk: injection %s in %ld ms", rc ? "failed" : "done", (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
    return rc;
}
