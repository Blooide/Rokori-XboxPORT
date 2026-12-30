/* The contract between Android-side code (System V, bionic layouts) and the host app. Shared by both sides. */
#ifndef RX_H
#define RX_H
#define RX_BASE 10000 /* host services beyond Linux's own call numbers */
enum { RX_THREAD_CREATE = RX_BASE, RX_SET_TP, RX_STACK, RX_LOG, RX_DL_PHDR, RX_DLOPEN, RX_DLSYM, RX_DLADDR, RX_RESOLVE, RX_INPUT, RX_KEYBOARD, RX_AUDIO, RX_WEB, RX_TEXT, RX_SECRET, RX_DISPLAY, RX_FAST_CLOCK, RX_EVENTS, RX_BUSY, RX_LEAVE }; /* RX_DISPLAY: the screen's refresh rate in thousandths of a hertz. RX_BUSY: how much of a core, in percent, the busiest of the engine's workers needed at least in each of the last three times this was asked. RX_LEAVE: 0: whether the program wants the running game left; 1: that is done, and whether the settings were written */
enum { RXS_LOAD = 1, RXS_SAVE, RXS_SIGN_IN = 0, RXS_STORAGE, RXS_COUNT }; /* RX_SECRET: load or save; which one; buffer; size. The app encrypts both for this player on this console */
struct rx_text { float x, y, w, h, size; int colour, secret; char text[1024]; }; /* RX_TEXT: what is being typed and where, or null. The platform draws it on Android too. Never logged */
/* RX_WEB's first argument. */
enum { RXW_HAS = 1, RXW_OPEN, RXW_CLOSE, RXW_NEXT }; /* open: address, title. next: buffer, size; gives an RXWE_ value */
enum { RXWE_NONE, RXWE_CLOSED, RXWE_MESSAGE }; /* the player closed the page; the page sent the app a message, now in the buffer */
struct rx_seen { volatile int stop, ticks, last, down; volatile unsigned keys; volatile float lx, ly, rx, ry, lt, rt; }; /* what Android code made of the controller: the last key code, and all it would tell Rokori */
/* RX_AUDIO's first argument. Output is always stereo float at the device's rate, input always mono 16-bit at the rate asked for. */
enum { RXA_HAS_OUT = 1, RXA_HAS_IN, RXA_OPEN_OUT, RXA_OPEN_IN, RXA_WAIT, RXA_WRITE, RXA_READ, RXA_DROPPED, RXA_CLOSE, RXA_MAY_LISTEN, RXA_ASK_MIC }; /* the last two: 1 allowed, -1 refused, 0 not decided. The last one may ask the player */
struct rx_audio { int rate, burst, device_rate, device_channels; };
/* What the player is doing, as the app last saw it. Read by the engine's main thread through RX_INPUT. */
struct rx_input { int pad; unsigned buttons; float lx, ly, rx, ry, lt, rt; /* sticks: right and up are positive */ int typed; char text[256]; /* new UTF-8 text since the last read; 8 is backspace, 13 is Enter */ };
enum { RXB_A = 1, RXB_B = 2, RXB_X = 4, RXB_Y = 8, RXB_LB = 16, RXB_RB = 32, RXB_VIEW = 64, RXB_MENU = 128, RXB_LS = 256, RXB_RS = 512, RXB_UP = 1024, RXB_DOWN = 2048, RXB_LEFT = 4096, RXB_RIGHT = 8192 };
/* Keyboard and mouse, in the order they happened. RX_EVENTS: buffer, room; gives how many. */
enum { RXE_KEY = 1, RXE_MOVE, RXE_AT, RXE_BUTTON, RXE_WHEEL }; /* key: a is Linux' number for it, b 1 for down; move: by x, y; at: x, y; button: a 0 left, 1 right, 3 middle; wheel: x notches */
struct rx_event { int kind, a, b; float x, y; };
#ifndef _WIN32
#define rx_syscall (*rx_host_syscall)
extern __attribute__((visibility("hidden"))) long rx_syscall(long, long, long, long, long, long, long);
extern __attribute__((visibility("hidden"))) unsigned long rx_tp_offset; /* where the thread pointer lives, relative to GS */
#endif
#endif
