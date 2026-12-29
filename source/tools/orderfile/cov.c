// Function-entry coverage for chrome (profiling only, never shipped). LD_PRELOAD: every known function entry in the
// main program's text gets a UDF instruction; the first call traps, is recorded with a global sequence number, and the
// original instruction is put back. entries.bin: sorted uint32 (address | thumb bit). Output: one file per process.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
static uintptr_t base;
static uint32_t *ent;
static uint32_t n;
static uint32_t *orig;
struct out {
  uint32_t pid, n;
  uint32_t seq;
  uint32_t pad;
  uint32_t hit[];
};  // hit[i]: place in the order of first calls, 0 = never called
static struct out *o;
static volatile uint32_t *hits;
static pid_t opid;
static char dir[200];
static int find(uint32_t a) {
  int lo = 0, hi = (int)n - 1;
  while (lo <= hi) {
    int m = (lo + hi) / 2;
    uint32_t v = ent[m] & ~1u;
    if (v == a) return m;
    if (v < a)
      lo = m + 1;
    else
      hi = m - 1;
  }
  return -1;
}
static void newout(void) {
  char p[260];
  snprintf(p, sizeof p, "%s/cov.%d", dir, (int)getpid());
  int fd = open(p, O_RDWR | O_CREAT, 0644);
  if (fd < 0) return;
  size_t sz = sizeof(struct out) + 4 * (size_t)n;
  if (ftruncate(fd, sz)) return;
  struct out *q = mmap(0, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (q == MAP_FAILED) return;
  q->pid = getpid();
  q->n = n;
  o = q;
  hits = q->hit;
  opid = getpid();
}
static void onill(int s, siginfo_t *si, void *u) {
  ucontext_t *c = u;
  uint32_t pc = c->uc_mcontext.arm_pc;
  int i = find((pc & ~1u) - base);
  if (i < 0) {
    static const char m[] = "cov: SIGILL elsewhere\n";
    (void)!write(2, m, sizeof m - 1);
    _exit(99);
  }
  if (o) hits[i] = __sync_add_and_fetch(&o->seq, 1);
  uintptr_t a = base + (ent[i] & ~1u);
  if (ent[i] & 1)
    *(volatile uint16_t *)a = (uint16_t)orig[i];
  else
    *(volatile uint32_t *)a = orig[i];
  __builtin___clear_cache((char *)a, (char *)a + 4);
}
static int cb(struct dl_phdr_info *i, size_t z, void *d) {
  base = i->dlpi_addr;
  ElfW(Phdr) *p = (void *)d;
  (void)p;
  for (int k = 0; k < i->dlpi_phnum; k++)
    if (i->dlpi_phdr[k].p_type == PT_LOAD && (i->dlpi_phdr[k].p_flags & PF_X)) {
      ((uintptr_t *)d)[0] = base + i->dlpi_phdr[k].p_vaddr;
      ((uintptr_t *)d)[1] = i->dlpi_phdr[k].p_memsz;
    }
  return 1;
}
static int (*r_sigaction)(int, const struct sigaction *, struct sigaction *);
int sigaction(int s, const struct sigaction *a, struct sigaction *old) {
  if (!r_sigaction) r_sigaction = dlsym(RTLD_NEXT, "sigaction");
  if (s == SIGILL && n && a) {
    if (old) memset(old, 0, sizeof *old);
    return 0;
  }
  return r_sigaction(s, a, old);
}
static int (*r_psm)(int, const sigset_t *, sigset_t *);
static int (*r_spm)(int, const sigset_t *, sigset_t *);
int pthread_sigmask(int h, const sigset_t *s, sigset_t *old) {
  if (!r_psm) r_psm = dlsym(RTLD_NEXT, "pthread_sigmask");
  sigset_t t;
  if (s && h != SIG_UNBLOCK) {
    t = *s;
    sigdelset(&t, SIGILL);
    s = &t;
  }
  return r_psm(h, s, old);
}
int sigprocmask(int h, const sigset_t *s, sigset_t *old) {
  if (!r_spm) r_spm = dlsym(RTLD_NEXT, "sigprocmask");
  sigset_t t;
  if (s && h != SIG_UNBLOCK) {
    t = *s;
    sigdelset(&t, SIGILL);
    s = &t;
  }
  return r_spm(h, s, old);
}
// Chrome resets all signal handlers in a forked child before exec: give the child its original code back.
static void child(void) {
  for (uint32_t i = 0; i < n; i++) {
    uintptr_t p = base + (ent[i] & ~1u);
    if (ent[i] & 1) {
      if (*(volatile uint16_t *)p == 0xDE42) *(volatile uint16_t *)p = (uint16_t)orig[i];
    } else if (*(volatile uint32_t *)p == 0xE7F042F0)
      *(volatile uint32_t *)p = orig[i];
  }
  uintptr_t t[2] = {0, 0};
  dl_iterate_phdr(cb, t);
  __builtin___clear_cache((char *)t[0], (char *)t[0] + t[1]);
  o = 0;
  hits = 0;
}
__attribute__((constructor)) static void init(void) {
  char exe[300];
  ssize_t l = readlink("/proc/self/exe", exe, sizeof exe - 1);
  if (l < 0) return;
  exe[l] = 0;
  if (l < 15 || strcmp(exe + l - 15, "/browser/chrome")) return;
  const char *ef = getenv("COV_ENTRIES"), *d = getenv("COV_DIR");
  if (!ef || !d) return;
  snprintf(dir, sizeof dir, "%s", d);
  int fd = open(ef, O_RDONLY);
  struct stat st;
  if (fd < 0 || fstat(fd, &st)) return;
  ent = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  uint32_t cnt = st.st_size / 4;
  uintptr_t t[2] = {0, 0};
  dl_iterate_phdr(cb, t);
  if (!t[0]) return;
  uintptr_t a = t[0] & ~4095u, e = (t[0] + t[1] + 4095) & ~4095u;
  if (mprotect((void *)a, e - a, PROT_READ | PROT_WRITE | PROT_EXEC)) {
    perror("cov mprotect");
    return;
  }
  orig = mmap(0, 4 * (size_t)cnt, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  n = cnt;
  newout();
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = onill;
  sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  if (!r_sigaction) r_sigaction = dlsym(RTLD_NEXT, "sigaction");
  r_sigaction(SIGILL, &sa, 0);
  pthread_atfork(0, 0, child);
  for (uint32_t i = 0; i < n; i++) {
    uintptr_t p = base + (ent[i] & ~1u);
    if (ent[i] & 1) {
      orig[i] = *(uint16_t *)p;
      *(uint16_t *)p = 0xDE42;
    } else {
      orig[i] = *(uint32_t *)p;
      *(uint32_t *)p = 0xE7F042F0;
    }
  }
  __builtin___clear_cache((char *)a, (char *)e);
  dprintf(2, "cov: %u entries armed in pid %d\n", n, (int)getpid());
}
