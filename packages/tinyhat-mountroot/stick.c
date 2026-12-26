#include <fcntl.h>
#include <linux/reboot.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>

enum { DISK = 3, RUN = 4 };

static long call(long n, long a, long b, long c)
{
	long r;
#if defined(__x86_64__)
	register long d __asm__("r10") = 0;
	__asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(d) : "rcx", "r11", "memory");
#elif defined(__i386__)
	__asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(0) : "memory");
#elif defined(__aarch64__)
	register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c, x3 __asm__("x3") = 0;
	__asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
	r = x0;
#endif
	return r;
}

static int present(int dir, const char *name)
{
	return call(SYS_faccessat, dir, (long)name, 0) == 0;
}

static void nap(long ms)
{
	long t[2] = {0, ms * 1000000};
	call(SYS_nanosleep, (long)t, 0, 0);
}

#if defined(__x86_64__) || defined(__i386__)
__attribute__((force_align_arg_pointer))
#endif
_Noreturn void
_start(void)
{
	call(SYS_mlockall, MCL_CURRENT | MCL_FUTURE, 0, 0);
	while (present(DISK, "dev"))
		nap(500);
	for (;; nap(200)) {
		long cmd = present(RUN, "tinyhat/stick/poweroff") ? LINUX_REBOOT_CMD_POWER_OFF
			   : present(RUN, "tinyhat/stick/reboot") ? LINUX_REBOOT_CMD_RESTART
								  : 0;
		if (cmd)
			call(SYS_reboot, (int)LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd);
	}
}
