// injector.c — Android x86_64 ptrace dlopen injector
// usage: injector <pid> <abs-path-to-lib.so>

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/mman.h>

#ifndef RTLD_NOW
#define RTLD_NOW 2
#endif

static unsigned long module_base(pid_t pid, const char *name) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512];
    unsigned long base = 0;
    while (fgets(line, sizeof line, f)) {
        if (strstr(line, name)) {
            sscanf(line, "%lx-", &base);
            break;
        }
    }
    fclose(f);
    return base;
}

static unsigned long sym_offset(const char *sym, const char *lib) {
    void *h = dlopen(lib, RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen self %s: %s\n", lib, dlerror()); return 0; }
    void *s = dlsym(h, sym);
    if (!s) { fprintf(stderr, "dlsym %s: %s\n", sym, dlerror()); dlclose(h); return 0; }
    dlclose(h);
    unsigned long base = module_base(getpid(), lib);
    if (!base) { fprintf(stderr, "self base of %s not found\n", lib); return 0; }
    return (unsigned long)s - base;
}

static int write_mem(pid_t pid, unsigned long addr, const void *buf, size_t len) {
    const unsigned char *p = buf;
    size_t i = 0;
    while (i < len) {
        unsigned long word_addr = addr + i;
        unsigned long aligned   = word_addr & ~(sizeof(long) - 1);
        size_t off = word_addr - aligned;

        errno = 0;
        unsigned long word = ptrace(PTRACE_PEEKDATA, pid, aligned, 0);
        if (errno) return -1;

        size_t chunk = sizeof(long) - off;
        if (chunk > len - i) chunk = len - i;

        memcpy((char*)&word + off, p + i, chunk);

        if (ptrace(PTRACE_POKEDATA, pid, aligned, word) == -1) return -1;
        i += chunk;
    }
    return 0;
}

static unsigned long remote_call(pid_t pid, unsigned long fn,
                                 unsigned long a0, unsigned long a1, unsigned long a2) {
    struct user_regs_struct regs, saved;
    if (ptrace(PTRACE_GETREGS, pid, 0, &regs) == -1) return 0;
    saved = regs;

    unsigned long sp = regs.rsp - 8;
    unsigned long zero = 0;
    if (write_mem(pid, sp, &zero, 8) != 0) return 0;

    regs.rsp = sp;
    regs.rip = fn;
    regs.rdi = a0;
    regs.rsi = a1;
    regs.rdx = a2;
    regs.rax = 0;

    if (ptrace(PTRACE_SETREGS, pid, 0, &regs) == -1) return 0;
    if (ptrace(PTRACE_CONT, pid, 0, 0) == -1) return 0;

    int status = 0;
    if (waitpid(pid, &status, 0) == -1) return 0;
    if (!WIFSTOPPED(status)) {
        fprintf(stderr, "child not stopped: 0x%x\n", status);
        return 0;
    }

    if (ptrace(PTRACE_GETREGS, pid, 0, &regs) == -1) return 0;
    unsigned long ret = regs.rax;

    ptrace(PTRACE_SETREGS, pid, 0, &saved);
    return ret;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: %s <pid> <lib.so>\n", argv[0]); return 1; }
    pid_t pid = (pid_t)atoi(argv[1]);
    const char *libpath = argv[2];
    if (pid <= 0) { fprintf(stderr, "bad pid\n"); return 1; }

    unsigned long dl_open_off = sym_offset("dlopen", "libdl.so");
    if (!dl_open_off) return 1;
    unsigned long mmap_off = sym_offset("mmap", "libc.so");
    if (!mmap_off) return 1;

    if (ptrace(PTRACE_ATTACH, pid, 0, 0) == -1) {
        fprintf(stderr, "attach: %s\n", strerror(errno));
        return 1;
    }
    int status = 0;
    if (waitpid(pid, &status, 0) == -1) { perror("waitpid"); return 1; }

    unsigned long target_dl = module_base(pid, "libdl.so");
    unsigned long target_lc = module_base(pid, "libc.so");
    if (!target_dl || !target_lc) {
        fprintf(stderr, "target libs not mapped\n");
        ptrace(PTRACE_DETACH, pid, 0, 0);
        return 1;
    }
    unsigned long dlopen_addr = target_dl + dl_open_off;
    unsigned long mmap_addr   = target_lc + mmap_off;

    size_t plen = strlen(libpath) + 1;
    unsigned long mem = remote_call(pid, mmap_addr, 0, 0x1000, PROT_READ | PROT_WRITE);
    if (!mem || mem == (unsigned long)-1) {
        fprintf(stderr, "mmap failed\n");
        ptrace(PTRACE_DETACH, pid, 0, 0);
        return 1;
    }
    if (write_mem(pid, mem, libpath, plen) != 0) {
        fprintf(stderr, "write_mem: %s\n", strerror(errno));
        ptrace(PTRACE_DETACH, pid, 0, 0);
        return 1;
    }

    unsigned long h = remote_call(pid, dlopen_addr, mem, RTLD_NOW, 0);
    if (!h) fprintf(stderr, "dlopen returned NULL (see logcat)\n");
    else    fprintf(stdout, "dlopen OK handle=0x%lx\n", h);

    ptrace(PTRACE_DETACH, pid, 0, 0);
    return h ? 0 : 2;
}
