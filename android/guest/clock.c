/* Rokori asks for the time tens of thousands of times a second. The host's clock needs none of what a full system call does, so it is called directly. */
#include <errno.h>
#include <time.h>
#include "syscall.h"
#include "rx.h"
static long (*volatile direct)(long, struct timespec *);
int __clock_gettime(clockid_t id, struct timespec *t) { long (*f)(long, struct timespec *) = direct; if (!f) direct = f = (long (*)(long, struct timespec *))rx_syscall(RX_FAST_CLOCK, 0, 0, 0, 0, 0, 0); return __syscall_ret(f(id, t)); }
weak_alias(__clock_gettime, clock_gettime);
