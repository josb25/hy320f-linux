/*
 * vemmiotrace: LD_PRELOAD tracer for the VE register window that libcedarc
 * maps from /dev/cedar_dev (major 150).
 *
 * mmap() of the cedar device returns a PROT_NONE "ghost" window; the real
 * mapping is kept aside. Every load/store to the ghost faults, the SIGSEGV
 * handler decodes the AArch64 instruction, performs the access on the real
 * window, logs it and steps over the instruction. ioctl()s on the device
 * are logged too, so register writes can be lined up with "start decode"
 * and "wait for interrupt".
 *
 * Log: $VETRACE (default /tmp/vetrace.log), one line per access:
 *   <seq> <tid> W|R <offset> <value> [pc]
 *   <seq> <tid> I <cmd> <arg> = <ret>
 *
 * Build: aarch64-linux-gnu-gcc -O2 -shared -fPIC -o vemmiotrace.so \
 *        vemmiotrace.c
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <ucontext.h>
#include <unistd.h>

#define CEDAR_MAJOR 150
#define MAXWIN 8

static struct win { uintptr_t ghost, real; size_t len; } wins[MAXWIN];
static int nwin, logfd = -1;
static volatile unsigned long seq;
static int inited;
static struct sigaction old_segv;

static void *sys_mmap(void *a, size_t l, int p, int f, int fd, off_t o)
{
	return (void *)syscall(SYS_mmap, a, l, p, f, fd, o);
}

/* ---- async-signal-safe output ---- */
static char *hex(char *p, uint64_t v, int digits)
{
	for (int i = digits - 1; i >= 0; i--)
		*p++ = "0123456789abcdef"[(v >> (i * 4)) & 0xf];
	return p;
}
static char *dec(char *p, unsigned long v)
{
	char t[24]; int n = 0;
	do t[n++] = '0' + v % 10; while (v /= 10);
	while (n) *p++ = t[--n];
	return p;
}
static void emit(char kind, uint64_t a, uint64_t b, uint64_t c, int bdig)
{
	char buf[128], *p = buf;
	if (logfd < 0) return;
	p = dec(p, __atomic_add_fetch(&seq, 1, __ATOMIC_RELAXED)); *p++ = ' ';
	p = dec(p, (unsigned long)syscall(SYS_gettid)); *p++ = ' ';
	*p++ = kind; *p++ = ' ';
	p = hex(p, a, kind == 'I' ? 8 : 3); *p++ = ' ';
	p = hex(p, b, bdig);
	*p++ = ' '; p = hex(p, c, kind == 'I' ? 8 : 6);
	*p++ = '\n';
	(void)!write(logfd, buf, p - buf);
}

static void init(void)
{
	if (inited) return;
	inited = 1;
	const char *f = getenv("VETRACE");
	logfd = open(f ? f : "/tmp/vetrace.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
}

static int is_cedar(int fd)
{
	struct stat st;
	return fd >= 0 && !fstat(fd, &st) && S_ISCHR(st.st_mode) && major(st.st_rdev) == CEDAR_MAJOR;
}

static struct win *find(uintptr_t a)
{
	for (int i = 0; i < nwin; i++)
		if (a >= wins[i].ghost && a < wins[i].ghost + wins[i].len)
			return &wins[i];
	return NULL;
}

/* ---- AArch64 load/store decode (the forms a C compiler emits for MMIO) ---- */
static uint64_t rd(ucontext_t *uc, int r) { return r == 31 ? 0 : uc->uc_mcontext.regs[r]; }
static void wr(ucontext_t *uc, int r, uint64_t v) { if (r != 31) uc->uc_mcontext.regs[r] = v; }
static uint64_t rn_get(ucontext_t *uc, int r) { return r == 31 ? uc->uc_mcontext.sp : uc->uc_mcontext.regs[r]; }
static void rn_set(ucontext_t *uc, int r, uint64_t v) { if (r == 31) uc->uc_mcontext.sp = v; else uc->uc_mcontext.regs[r] = v; }

static uint64_t access_real(uintptr_t real, int size, int store, uint64_t v)
{
	switch (size) {
	case 0: if (store) *(volatile uint8_t *)real = v;  else v = *(volatile uint8_t *)real;  break;
	case 1: if (store) *(volatile uint16_t *)real = v; else v = *(volatile uint16_t *)real; break;
	case 2: if (store) *(volatile uint32_t *)real = v; else v = *(volatile uint32_t *)real; break;
	default: if (store) *(volatile uint64_t *)real = v; else v = *(volatile uint64_t *)real; break;
	}
	return v;
}

static void one(ucontext_t *uc, struct win *w, uintptr_t ga, int size, int store, int rt)
{
	uint64_t off = ga - w->ghost, v = store ? rd(uc, rt) : 0;
	if (size < 3 && store) v &= (1ull << (8 << size)) - 1;
	v = access_real(w->real + off, size, store, v);
	if (!store) wr(uc, rt, v);
	emit(store ? 'W' : 'R', off, v, uc->uc_mcontext.pc & 0xffffff, size == 3 ? 16 : 8);
}

static int emulate(ucontext_t *uc, uintptr_t fa)
{
	struct win *w = find(fa);
	uint32_t in = *(uint32_t *)uc->uc_mcontext.pc;
	if (!w) return 0;
	int rt = in & 31, rn = (in >> 5) & 31;

	/* LDR/STR (immediate unsigned, unscaled, pre/post, register), integer */
	if ((in & 0x3f000000) == 0x39000000 || (in & 0x3f200000) == 0x38000000 ||
	    (in & 0x3f200c00) == 0x38200800) {
		int size = in >> 30, opc = (in >> 22) & 3;
		if (opc == 2 && size == 3) return 0;          /* prfm */
		int store = opc == 0;
		uintptr_t ga = fa;
		if ((in & 0x3f000000) == 0x38000000 && !(in & (1 << 21))) {
			int mode = (in >> 10) & 3;               /* 0 unscaled, 1 post, 3 pre */
			int64_t imm = ((int64_t)((in >> 12) & 0x1ff) << 55) >> 55;
			uint64_t base = rn_get(uc, rn);
			if (mode == 1) { ga = base; rn_set(uc, rn, base + imm); }
			else if (mode == 3) { ga = base + imm; rn_set(uc, rn, ga); }
		}
		one(uc, w, ga, size, store, rt);
		if (opc >= 2 && !store) {                    /* ldrs*: sign-extend */
			uint64_t v = rd(uc, rt); int bits = 8 << size;
			v = (uint64_t)(((int64_t)v << (64 - bits)) >> (64 - bits));
			if (opc == 3) v &= 0xffffffff;
			wr(uc, rt, v);
		}
		uc->uc_mcontext.pc += 4;
		return 1;
	}
	/* LDP/STP (32/64-bit integer): post, offset, pre */
	if ((in & 0x3a000000) == 0x28000000 && !(in & (1 << 26))) {
		int size = (in >> 31) ? 3 : 2, store = !(in & (1 << 22));
		int rt2 = (in >> 10) & 31, mode = (in >> 23) & 3;
		int64_t imm = (((int64_t)((in >> 15) & 0x7f) << 57) >> 57) << size;
		uint64_t base = rn_get(uc, rn), ga = mode == 1 ? base : base + imm;
		one(uc, w, ga, size, store, rt);
		one(uc, w, ga + (1 << size), size, store, rt2);
		if (mode == 1 || mode == 3) rn_set(uc, rn, base + imm);
		uc->uc_mcontext.pc += 4;
		return 1;
	}
	emit('?', fa - w->ghost, in, uc->uc_mcontext.pc & 0xffffff, 8);
	return 0;
}

static void segv(int sig, siginfo_t *si, void *ctx)
{
	if (emulate(ctx, (uintptr_t)si->si_addr))
		return;
	sigaction(SIGSEGV, &old_segv, NULL);       /* not ours: crash normally */
	raise(sig);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	init();
	void *r = sys_mmap(addr, len, prot, flags, fd, off);
	if (r == MAP_FAILED || !is_cedar(fd) || nwin >= MAXWIN)
		return r;
	void *g = sys_mmap(NULL, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (g == MAP_FAILED) return r;
	if (!nwin) {
		struct sigaction sa = { .sa_sigaction = segv, .sa_flags = SA_SIGINFO | SA_NODEFER };
		sigaction(SIGSEGV, &sa, &old_segv);
	}
	wins[nwin++] = (struct win){ (uintptr_t)g, (uintptr_t)r, len };
	emit('M', len, (uintptr_t)r, off, 16);
	return g;
}
void *mmap64(void *a, size_t l, int p, int f, int fd, off_t o) __attribute__((alias("mmap")));

int ioctl(int fd, unsigned long cmd, ...)
{
	va_list ap; va_start(ap, cmd);
	unsigned long arg = va_arg(ap, unsigned long);
	va_end(ap);
	init();
	int ret = syscall(SYS_ioctl, fd, cmd, arg);
	if (is_cedar(fd))
		emit('I', cmd, arg, (uint32_t)ret, 16);
	return ret;
}
