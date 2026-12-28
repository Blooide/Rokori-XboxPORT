/* Replaces musl's arch/x86_64/syscall_arch.h: Linux system calls become calls into the host app. */
#define __SYSCALL_LL_E(x) (x)
#define __SYSCALL_LL_O(x) (x)
#include "rx.h"
#define __syscall0(n) rx_syscall(n,0,0,0,0,0,0)
static inline long (__syscall1)(long n,long a){return rx_syscall(n,a,0,0,0,0,0);}
static inline long (__syscall2)(long n,long a,long b){return rx_syscall(n,a,b,0,0,0,0);}
static inline long (__syscall3)(long n,long a,long b,long c){return rx_syscall(n,a,b,c,0,0,0);}
static inline long (__syscall4)(long n,long a,long b,long c,long d){return rx_syscall(n,a,b,c,d,0,0);}
static inline long (__syscall5)(long n,long a,long b,long c,long d,long e){return rx_syscall(n,a,b,c,d,e,0);}
static inline long (__syscall6)(long n,long a,long b,long c,long d,long e,long f){return rx_syscall(n,a,b,c,d,e,f);}
#define IPC_64 0
