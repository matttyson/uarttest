/*
 * SPDX-License-Identifier: Unlicense
 *
 * uarttest: tests 86Box's serial port from Windows 3.1, standard mode (WIN /S); the Linux half is uarthost.
 *   uarttest [COMn [BAUD [BLOCKS]]]      default COM1 57600 20
 * 1. Chip checks, straight on the UART before Windows opens the port: transmit interrupts and timing, the IIR after a write,
 *    receive overruns (all in loopback mode, 9600 8N1) and the speed of bytes coming from the host.
 * 2. Stress: blocks of random packets through OpenComm/WriteComm/ReadComm, the host streaming back in odd blocks.
 * One verdict for everything.  The report goes to UARTTEST.LOG next to the program (else C:\) and, polled, to uarthost.
 * A failed chip check is followed by its register trace: time in us, R/W, register, value, xN = read N times without change. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <conio.h>
#include <dos.h>
#include "packet.h"
#define CH 1243L                                /* timer ticks in a 10-bit character at 9600 baud */
#define BITS10(t) ((long)(t) * 100 / CH)        /* ticks to tenths of a bit time */
#define US(t) ((unsigned long)(t) * 1000 / 1193)
#define BURST 48

static HWND hwnd;
static int cid = -1, com = 1, blocks = 20, quit, fails, notrun;
static unsigned baud = 57600U, B;
static char far *lg; static unsigned nlg;       /* the report */
static char line[16][90]; static int nline;

static void pump(void)
{
    MSG m;
    while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessage(&m); }
}

static void out(const char *f, ...)             /* a line of the report */
{
    static char s[300]; va_list a; int n;
    va_start(a, f); n = vsprintf(s, f, a); va_end(a);
    s[n++] = '\r'; s[n++] = '\n';
    if (nlg + n < 60000U) { _fmemcpy(lg + nlg, s, n); nlg += n; }
}

static void show(const char *f, ...)            /* a line in the window */
{
    va_list a;
    if (nline == 16) { memmove(line[0], line[1], sizeof line - sizeof line[0]); nline--; }
    va_start(a, f); vsprintf(line[nline++], f, a); va_end(a);
    InvalidateRect(hwnd, NULL, TRUE); UpdateWindow(hwnd);
}

static void save(void)
{
    char p[144], *q; HFILE h;
    GetModuleFileName(NULL, p, sizeof p); q = strrchr(p, '\\'); strcpy(q ? q + 1 : p, "UARTTEST.LOG");
    h = _lcreat(p, 0); if (h == HFILE_ERROR) h = _lcreat("C:\\UARTTEST.LOG", 0);
    if (h != HFILE_ERROR) { _lwrite(h, lg, nlg); _lclose(h); }
}

LRESULT CALLBACK __export wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps; int i;
    if (m == WM_PAINT) {
        BeginPaint(h, &ps);
        for (i = 0; i < nline; i++) TextOut(ps.hdc, 8, 6 + 17 * i, line[i], strlen(line[i]));
        EndPaint(h, &ps); return 0;
    }
    if (m == WM_DESTROY) { quit = 1; PostQuitMessage(0); return 0; }
    return DefWindowProc(h, m, w, l);
}

/* ---- time (timer channel 2) and traced register access ---- */
typedef struct { char op; unsigned char reg, val; unsigned n; unsigned long t, last; } TR;
#define NTR 48
static TR tr[NTR]; static int ntr, lost, prev[8], frozen;      /* frozen: keep the trace as it is */
static unsigned lastpit; static unsigned long T;

static void tick(void)
{
    unsigned n;
    outp(0x43, 0x80); n = inp(0x42); n |= inp(0x42) << 8;
    T += (unsigned)(lastpit - n); lastpit = n;
}
static void trace(int op, int r, int v)
{
    TR *p;
    tick(); if (frozen) return;
    if (op == 'R' && prev[r] >= 0 && tr[prev[r]].val == v) { p = &tr[prev[r]]; p->n++; p->last = T; return; }
    if (ntr == NTR) { lost++; return; }
    p = &tr[ntr]; p->op = (char)op; p->reg = (unsigned char)r; p->val = (unsigned char)v; p->n = 1; p->t = p->last = T;
    if (op == 'W') memset(prev, -1, sizeof prev); else prev[r] = ntr;
    ntr++;
}
static int rd(int r) { int v = inp(B + r); trace('R', r, v); return v; }
static void wr(int r, int v) { outp(B + r, v); trace('W', r, v); }
static void t0(void) { if (!frozen) { ntr = lost = 0; memset(prev, -1, sizeof prev); } tick(); T = 0; }
static void dump(void)
{
    static char *rn[] = { "RBR", "IER", "IIR", "LCR", "MCR", "LSR", "MSR", "SCR" }; int i; TR *p;
    for (i = 0; i < ntr; i++) {
        p = &tr[i];
        if (p->n > 1) out("      %7lu us  %c %s %02X  x%u until %lu us", US(p->t), p->op, (char *)rn[p->reg], p->val, p->n, US(p->last));
        else out("      %7lu us  %c %s %02X", US(p->t), p->op, (char *)(p->op == 'W' && !p->reg ? "THR" : p->op == 'W' && p->reg == 2 ? "FCR" : rn[p->reg]), p->val);
    }
    if (lost) out("      (%d more accesses not kept)", lost);
}
static int bad;                                 /* in the current check */
static void is(const char *what, int got, int want)
{
    if (got != want) bad++;
    out("    %-44s %02X, want %02X%s", what, got, want, got == want ? "" : "   <-- WRONG");
}
static void count(const char *what, int got, int want)
{
    if (got != want) bad++;
    out("    %-44s %d, want %d%s", what, got, want, got == want ? "" : "   <-- WRONG");
}
static long round10;                            /* how long one polling round takes here, tenths of a bit */
static void range(const char *what, long got, long lo, long hi)         /* tenths of a bit */
{
    int ok = got >= lo && got <= hi; char s[16];
    if (!ok) bad++;
    if (got < 0) strcpy(s, "never,"); else sprintf(s, "%ld.%ld", got / 10, got % 10);
    out("    %-44s %s bit times, want %ld.%ld to %ld.%ld%s", what, s, lo / 10, lo % 10, hi / 10, hi % 10, ok ? "" : "   <-- WRONG");
}
static void begin(const char *name) { bad = frozen = 0; out("  %s", name); }
static void done(const char *name)
{
    if (bad) { fails++; dump(); }
    out("    %s", bad ? "FAILED" : "ok"); show("%-50s %s", name, bad ? "FAILED" : "ok");
    pump();
}

/* ---- chip checks ---- */
static void empty(void) { int i; for (i = 0; i < 99 && (inp(B + 5) & 1); i++) inp(B); }
static void idle(void) { tick(); T = 0; while ((inp(B + 5) & 0x60) != 0x60 && T < 60 * CH) tick(); empty(); }

static void tx(const char *name, int n, int fifo)
{
    int i, l, v, ints = 0, w; long first = -1, temt = -1;
    begin(name);
    _disable(); idle(); inp(B + 2); t0();
    for (i = 0; i < n; i++) {
        if (!fifo && i) while (!(rd(5) & 0x20) && T < (unsigned long)(n + 3) * CH) ;
        wr(0, 'a' + i);
    }
    while (T < (unsigned long)(n + n / 8 + 3) * CH) {
        l = rd(5); if (temt < 0 && (l & 0x40)) temt = T;
        v = rd(2) & 15; if (v == 2) { ints++; if (first < 0) first = T; }
    }
    _enable();
    if (fifo || n == 1) {
        count("transmit interrupts", ints, 1);
        w = !fifo ? 10 : n == 1 ? 100 : 10 + 100 * (n - 1);
        range("interrupt after", first < 0 ? -1 : BITS10(first), w < 20 ? 0 : w - 20, w + 20 + round10);
    }
    range("all sent after", temt < 0 ? -1 : BITS10(temt), 10 + 100L * n - 15, 10 + 100L * n + 20 + round10);
    done(name);
}

static void stale(void)
{
    static char name[] = "FIFO on: IIR after a write to the THR"; int a, b;
    begin(name); _disable(); idle(); inp(B + 2); t0();
    wr(0, 'x'); while (!(rd(5) & 0x40) && T < 4 * CH) ;
    wr(0, 'y'); a = rd(2) & 15; b = rd(5) & 0x20;       /* the interrupt was pending; the write must take it away */
    _enable(); is("IIR", a, 1); is("LSR bit 5", b, 0); done(name);
}

static void overrun(void)
{
    static char name[] = "FIFO on: receive overruns"; static char s[40]; int r, i, v[4], kept;
    begin(name); outp(B + 1, 4); outp(B + 2, 0xC7);
    for (r = 1; r <= 3; r++) {
        _disable(); idle(); inp(B + 5); t0();
        for (i = 0; i < 16; i++) outp(B, i);
        while (T < 18 * CH) tick();
        for (i = 0; i < 4; i++) wr(0, i);
        while (T < 24 * CH) tick();
        v[0] = rd(2) & 15; v[1] = rd(5) & 2; v[2] = rd(2) & 15; v[3] = rd(5) & 2;
        for (kept = 0; kept < 99 && (inp(B + 5) & 1); kept++) inp(B);
        _enable(); pump();
        sprintf(s, "round %d: IIR", r); is(s, v[0], 6); is("  overrun bit", v[1], 2); is("  IIR after reading the LSR", v[2], 1);
        is("  overrun bit, second read", v[3], 0); count("  bytes kept", kept, 16);
        if (bad) frozen = 1;                    /* show the first round that failed */
    }
    done(name);
}

static int host(void)                           /* wait for uarthost's knock */
{
    DWORD t = GetTickCount();
    while (!quit && GetTickCount() - t < 120000L) { if (inp(B + 5) & 1) return 1; pump(); }
    return 0;
}

static void rxrate(int slow)                    /* slow: read only every 8 characters */
{
    char name[60]; int n = 0, c, l, oe = 0, wrong = 0, unread = 0; unsigned long first = 0, end = 0, w; DWORD t;
    sprintf(name, "FIFO on: %d bytes at once from the host%s", BURST, slow ? ", read slowly" : "");
    begin(name); outp(B + 2, 0xC7);
    t = GetTickCount(); while (GetTickCount() - t < 300) { empty(); pump(); }
    inp(B + 5); t0(); wr(0, 'T'); t = GetTickCount();
    while (!(inp(B + 5) & 1) && GetTickCount() - t < 3000) tick();
    _disable(); tick(); end = first = T;
    while (T - end < 12 * CH && n < 99) {
        l = rd(5); if (l & 2) oe++;
        if (l & 1) { if ((c = inp(B)) != n) { wrong++; trace('R', 0, c); } n++; end = T; unread = 1; }
        else if (slow && unread) { w = T + 8 * CH; while (T < w) tick(); end = T; unread = 0; }
    }
    _enable();
    count("bytes received", n, BURST); count("out of order", wrong, 0); count("overruns", oe, 0);
    if (!slow) range("time per byte", n > 1 ? BITS10(end - first) / (n - 1) : -1, 93, 107);
    done(name);
}

static void chip(void)
{
    int mcr = inp(B + 4), lcr = inp(B + 3), ier, dl, dm, p61 = inp(0x61), fifo, i;
    outp(B + 3, lcr & 0x7F); ier = inp(B + 1);
    outp(0x61, p61 & ~2 | 1); outp(0x43, 0xB4); outp(0x42, 0); outp(0x42, 0);
    outp(B + 1, 0); outp(B + 3, 0x83); dl = inp(B); dm = inp(B + 1); outp(B, 12); outp(B + 1, 0); outp(B + 3, 3);
    outp(B + 4, 0x10); outp(B + 2, 0); outp(B + 1, 2);  /* loopback; OUT2 off: no IRQ to the CPU */
    _disable(); t0(); for (i = 0; i < 16; i++) { rd(5); rd(2); } _enable(); round10 = BITS10(T) / 16;
    out("Chip checks (port %03Xh, 9600 8N1; one polling round takes %ld.%ld bit times)", B, round10 / 10, round10 % 10);
    tx("FIFO off: 1 byte", 1, 0); tx("FIFO off: 9 bytes", 9, 0);
    outp(B + 2, 0xC7); fifo = (inp(B + 2) & 0xC0) == 0xC0;
    if (!fifo) { notrun++; out("  No working FIFO (IIR %02X): not a 16550A.  FIFO checks NOT RUN", inp(B + 2)); show("No 16550A: FIFO checks not run"); }
    else {
        tx("FIFO on: 1 byte", 1, 1); tx("FIFO on: 5 bytes", 5, 1); tx("FIFO on: 16 bytes", 16, 1);
        stale(); overrun();
    }
    outp(B + 1, 0); outp(B + 2, 0); outp(B + 4, 3); empty();
    save(); show("Waiting for uarthost");
    if (!host()) { if (!quit) { notrun++; out("uarthost did not answer: receive speed and stress NOT RUN"); } blocks = 0; }
    else if (fifo) { rxrate(0); rxrate(1); }
    outp(B + 1, 0); outp(B + 2, 0); empty();
    outp(B + 3, 0x83); outp(B, dl); outp(B + 1, dm); outp(B + 3, lcr); outp(B + 1, ier); outp(B + 4, mcr); outp(0x61, p61);
}

/* ---- stress through Windows' driver ---- */
static int stalls, left, errs, allerrs, ier, lsr; static unsigned short seq; static RX rx;
static unsigned char block[PKT * PKTS_PER_BLOCK], in[512];
static struct { DWORD t; unsigned q, in; } hist[12]; static unsigned nh;
static COMSTAT cs;

static int receive(void)                        /* read and check what has come; returns the bytes still to be sent */
{
    int n = ReadComm(cid, (LPSTR)in, sizeof in), i;
    if (n < 0) n = -n;
    for (i = 0; i < n; i++) rxbyte(&rx, in[i]);
    errs |= GetCommError(cid, &cs);
    return cs.cbOutQue;
}
static void put(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void packet(unsigned char *p, int type, int b)
{
    int i;
    for (i = 4; i < PKT - 2; i++) p[i] = (unsigned char)(rand() >> 5);
    if (type != 'D') {
        put(p + 4, b); put(p + 6, blocks); put(p + 8, stalls); put(p + 10, left); put(p + 12, (unsigned)rx.good); put(p + 14, (unsigned)rx.lost);
        p[16] = (unsigned char)ier; p[17] = (unsigned char)lsr; p[18] = (unsigned char)allerrs;
    }
    seal(p, type, seq++);
}
static void drain(int b, unsigned size)         /* wait until Windows has sent everything, or has stopped */
{
    DWORD t = GetTickCount(), start = t; int q, last = -1, iir, mcr, msr; unsigned i;
    nh = 0;
    while (!quit && (q = receive()) > 0) {
        if (q != last) {
            last = q; t = GetTickCount();
            i = nh++ % 12; hist[i].t = t - start; hist[i].q = q; hist[i].in = cs.cbInQue;
        } else if (GetTickCount() - t > 2000) {
            _disable(); ier = inp(B + 1); mcr = inp(B + 4); iir = inp(B + 2); lsr = inp(B + 5); msr = inp(B + 6); _enable();
            stalls++; left = q;
            out("  STALL in block %d (host %s): %d of %u bytes not sent", b, b & 1 ? "streaming" : "only listening", q, size);
            out("    IER %02X%s  IIR %02X  LSR %02X%s  MCR %02X  MSR %02X  PIC mask %02X", ier, ier & 2 ? "" : " (transmit interrupt OFF)", iir,
                lsr, (lsr & 0x60) == 0x60 ? " (chip has nothing to send)" : "", mcr, msr, inp(0x21));
            out("    COMSTAT status %02X, in queue %u, out queue %u; error flags in this block %04X", cs.status, cs.cbInQue, cs.cbOutQue, errs);
            out("    last changes of the out queue (ms since WriteComm: bytes left, bytes waiting to be read):");
            for (i = nh > 12 ? nh - 12 : 0; i < nh; i++) out("      %5lu: %u, %u", hist[i % 12].t, hist[i % 12].q, hist[i % 12].in);
            FlushComm(cid, 0);                  /* drop the rest; the next WriteComm starts it again */
            return;
        }
        pump();
    }
}
static void settle(void)                        /* wait until uarthost has been quiet for 0.3 s */
{
    DWORD t = GetTickCount(); unsigned long g = rx.good; int n = rx.n;
    while (!quit && GetTickCount() - t < 300) {
        receive(); pump();
        if (rx.good != g || rx.n != n) { g = rx.good; n = rx.n; t = GetTickCount(); }
    }
}
static void errors(int b)
{
    if (errs) out("  block %d: GetCommError %04X:%s%s%s%s%s", b, errs, errs & CE_RXOVER ? " receive queue full" : "", errs & CE_OVERRUN ? " overrun" : "",
        errs & CE_RXPARITY ? " parity" : "", errs & CE_FRAME ? " framing" : "", errs & CE_BREAK ? " break" : "");
    allerrs |= errs; errs = 0;
}
static void stress(const char *port)
{
    DCB d; char s[40]; int b, i, st0; unsigned long l0; DWORD t, slowest = 0;
    out("Stress: %u baud, %d blocks of %d bytes, through COMM.DRV", baud, blocks, (int)sizeof block);
    sprintf(s, "%s:9600,n,8,1", port); cid = OpenComm(port, 4096, 4096);
    if (cid >= 0 && BuildCommDCB(s, &d) >= 0) { d.Id = (BYTE)cid; d.BaudRate = baud; d.fBinary = 1; i = SetCommState(&d); } else i = -1;
    if (i < 0) { notrun++; out("  Cannot open or set %s (OpenComm %d): stress NOT RUN", port, cid); show("Cannot open %s", port); if (cid >= 0) CloseComm(cid); return; }
    show("Stress");
    srand((unsigned)GetTickCount());
    for (b = 1; b <= blocks && !quit; b++) {
        settle(); st0 = stalls; l0 = rx.lost;
        for (i = 0; i < PKTS_PER_BLOCK; i++) packet(block + i * PKT, i ? 'D' : 'B', b);
        t = GetTickCount(); WriteComm(cid, (LPSTR)block, sizeof block); drain(b, sizeof block); t = GetTickCount() - t;
        if (stalls == st0 && t > slowest) slowest = t;
        errors(b); if (rx.lost != l0) out("  block %d: %lu packets from the host lost", b, rx.lost - l0);
        nline--; show("Stress: block %d of %d, %d stalls; from the host %lu packets good, %lu lost", b, blocks, stalls, rx.good, rx.lost);
    }
    settle(); packet(block, 'E', blocks); WriteComm(cid, (LPSTR)block, PKT); drain(blocks, PKT); settle(); errors(blocks);
    CloseComm(cid);
    out("  %d stalls; from the host %lu packets good, %lu lost; error flags %04X", stalls, rx.good, rx.lost, allerrs);
    out("  slowest block without a stall %lu ms, %lu ms at line speed", slowest, sizeof block * 10000UL / baud);
    if (stalls || rx.lost || allerrs) fails++;
}

static void upload(void)                        /* the report to uarthost, polled: this works with every fault tested here */
{
    static char mark[] = "\n#UARTLOG\n"; unsigned i, n = nlg + 10, c; DWORD t = GetTickCount();
    c = crc16((unsigned char far *)lg, nlg);
    outp(B + 1, 0); outp(B + 3, 0x83); outp(B, (unsigned)(115200UL / baud)); outp(B + 1, 0); outp(B + 3, 3); outp(B + 2, 0); outp(B + 4, 3);
    for (i = 0; i < n + 5 && !quit && GetTickCount() - t < 60000L; i++) {
        while (!(inp(B + 5) & 0x20) && GetTickCount() - t < 60000L) ;
        outp(B, i < 10 ? mark[i] : i < n ? lg[i - 10] : i == n ? 0 : i == n + 1 ? c & 255 : i == n + 2 ? c >> 8 : 4);
        if (!(i & 63)) pump();
    }
}

int PASCAL WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int how)
{
    static unsigned base[5] = { 0, 0x3F8, 0x2F8, 0x3E8, 0x2E8 };
    WNDCLASS wc; char port[8]; DWORD f = GetWinFlags(); const char *v;
    sscanf(cmd, "%*[Cc]%*[Oo]%*[Mm]%d %u %d", &com, &baud, &blocks);
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc; wc.hInstance = hi; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH); wc.lpszClassName = "uarttest"; RegisterClass(&wc);
    hwnd = CreateWindow("uarttest", "uarttest: 86Box serial port test", WS_OVERLAPPEDWINDOW, 10, 10, 600, 330, NULL, NULL, hi, NULL);
    ShowWindow(hwnd, SW_SHOWNORMAL); UpdateWindow(hwnd);
    lg = GlobalLock(GlobalAlloc(GMEM_FIXED, 60000L)); sprintf(port, "COM%d", com);
    if (!lg || com < 1 || com > 4 || baud < 300) { MessageBox(hwnd, "UARTTEST [COMn [BAUD [BLOCKS]]]", "uarttest", MB_OK); return 2; }
    B = base[com];
    out("uarttest: %s %u baud, Windows %d.%02d, %s mode, %s", port, baud, LOBYTE(GetVersion()), HIBYTE(GetVersion()), f & WF_ENHANCED ? "386 enhanced" : "standard",
        f & WF_CPU286 ? "286" : f & WF_CPU386 ? "386" : "486 or later");
    if (f & WF_ENHANCED) { MessageBox(hwnd, "Start Windows with WIN /S: enhanced mode does not let a program time the port.", "uarttest", MB_OK); return 2; }
    chip();
    if (blocks > 0 && !quit) stress(port);
    v = fails ? "FAILED" : notrun ? "INCOMPLETE" : "PASSED";
    out("RESULT: %s (%d failed, %d not run)", v, fails, notrun); show("%s", v);
    save(); if (!quit) upload();
    while (!quit) { WaitMessage(); pump(); }
    return fails != 0;
}
