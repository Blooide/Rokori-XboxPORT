/* glibc's stack-trace calls, over the unwinder and our dladdr. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
int backtrace(void **, int); void backtrace_symbols_fd(void *const *, int, int); char **backtrace_symbols(void *const *, int);
#ifdef __cplusplus
}
#endif
