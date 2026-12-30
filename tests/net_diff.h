// The same random network calls on real Linux and through android/kernel.cpp: every answer must be the same. tests/net_diff.sh compares them.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
static unsigned nd_seed; static int nd_rnd(int n) { nd_seed = nd_seed * 1103515245 + 12345; return (int)((nd_seed >> 8) % (unsigned)n); }
static void nd_pair(int type, int *a, int *b) { // over loopback
    struct sockaddr_in x = {AF_INET}, y = {AF_INET}; socklen_t n = sizeof x; x.sin_addr.s_addr = y.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (type == SOCK_DGRAM) { *a = socket(AF_INET, type | SOCK_NONBLOCK, 0); *b = socket(AF_INET, type | SOCK_NONBLOCK, 0); bind(*a, (void *)&x, n); bind(*b, (void *)&y, n); getsockname(*a, (void *)&x, &n); getsockname(*b, (void *)&y, &n); connect(*a, (void *)&y, n); connect(*b, (void *)&x, n); return; }
    int l = socket(AF_INET, type, 0); bind(l, (void *)&x, n); listen(l, 1); getsockname(l, (void *)&x, &n); *a = socket(AF_INET, type, 0); connect(*a, (void *)&x, n); *b = accept(l, 0, 0); close(l); int one = 1; setsockopt(*a, 6, 1, &one, 4); setsockopt(*b, 6, 1, &one, 4); /* nothing held back */ fcntl(*a, F_SETFL, O_NONBLOCK); fcntl(*b, F_SETFL, O_NONBLOCK); }
static void net_diff(unsigned seed, int steps, void (*out)(const char *)) {
    nd_seed = seed; int fd[7], ep = epoll_create1(0), in[7] = {0}, closed = 0; char line[400], buf[4096]; memset(buf, 7, sizeof buf); nd_pair(SOCK_DGRAM, &fd[0], &fd[1]); nd_pair(SOCK_STREAM, &fd[2], &fd[3]); fd[4] = eventfd(0, EFD_NONBLOCK); pipe(&fd[5]); fcntl(fd[5], F_SETFL, O_NONBLOCK); fcntl(fd[6], F_SETFL, O_NONBLOCK);
    const unsigned kinds[] = {0, EPOLLIN, EPOLLOUT, EPOLLIN | EPOLLOUT, EPOLLIN, EPOLLOUT | EPOLLONESHOT, EPOLLIN | EPOLLONESHOT}; // not EPOLLET: Linux repeats such an event whenever a packet comes, needed or not
    for (int s = 0; s < steps; ++s) { int w = nd_rnd(100), i = nd_rnd(7), n = 1 + nd_rnd(900); long r = 0; int e = 0; line[0] = 0; errno = 0;
        if (w < 22) { int k = nd_rnd(4); r = send(fd[k], buf, (size_t)n, MSG_NOSIGNAL); e = r < 0 ? errno : 0; snprintf(line, sizeof line, "%d send %d %d: %ld %d", s, k, n, r, e); }
        else if (w < 44) { int k = nd_rnd(4), f = nd_rnd(5) ? 0 : MSG_PEEK; r = recv(fd[k], buf, (size_t)n, f); e = r < 0 ? errno : 0; snprintf(line, sizeof line, "%d recv %d %d %d: %ld %d", s, k, n, f, r, e); }
        else if (w < 50) { unsigned long long v = 1 + (unsigned)n; r = nd_rnd(2) ? write(fd[4], &v, 8) : read(fd[4], &v, 8); e = r < 0 ? errno : 0; snprintf(line, sizeof line, "%d eventfd: %ld %d %llu", s, r, e, r == 8 ? v : 0); }
        else if (w < 57) { r = nd_rnd(2) ? write(fd[6], buf, (size_t)n) : read(fd[5], buf, (size_t)n); e = r < 0 ? errno : 0; snprintf(line, sizeof line, "%d pipe %d: %ld %d", s, n, r, e); }
        else if (w < 70) { int op = nd_rnd(8) ? (in[i] ? EPOLL_CTL_MOD : EPOLL_CTL_ADD) : nd_rnd(3) + 1; unsigned k = kinds[nd_rnd(7)]; struct epoll_event v = {k}; v.data.u64 = (unsigned long long)i; r = epoll_ctl(ep, op, fd[i], &v); e = r < 0 ? errno : 0; if (!r) in[i] = op != EPOLL_CTL_DEL; snprintf(line, sizeof line, "%d ctl %d %d %x: %ld %d", s, op, i, k, r, e); }
        else if (w < 88) { struct epoll_event v[8]; unsigned got[7] = {0}; r = epoll_wait(ep, v, 8, 0); for (int k = 0; k < r; ++k) got[v[k].data.u64] = v[k].events; int o = snprintf(line, sizeof line, "%d wait: %ld", s, r); for (int k = 0; k < 7; ++k) o += snprintf(line + o, sizeof line - (size_t)o, " %x", got[k]); }
        else if (w < 95) { struct pollfd p[7]; for (int k = 0; k < 7; ++k) p[k].fd = fd[k], p[k].events = (short)(nd_rnd(4) ? POLLIN | POLLOUT : POLLIN), p[k].revents = 0; r = poll(p, 7, 0); int o = snprintf(line, sizeof line, "%d poll: %ld", s, r); for (int k = 0; k < 7; ++k) o += snprintf(line + o, sizeof line - (size_t)o, " %x", p[k].revents); }
        else if (w < 98) { int k = nd_rnd(4), a = -1; r = ioctl(fd[k], FIONREAD, &a); snprintf(line, sizeof line, "%d waiting in %d: %ld %d", s, k, r, a); }
        else if (w == 98 && !closed) { closed = 1; r = shutdown(fd[2], SHUT_WR); snprintf(line, sizeof line, "%d shutdown: %ld", s, r); }
        else { int a = nd_rnd(2) * 2; close(fd[a]); close(fd[a + 1]); in[a] = in[a + 1] = 0; if (a) closed = 0; nd_pair(a ? SOCK_STREAM : SOCK_DGRAM, &fd[a], &fd[a + 1]); snprintf(line, sizeof line, "%d new pair %d", s, a); }
        out(line); usleep(1500); }
    for (int k = 0; k < 7; ++k) close(fd[k]); close(ep);
}
