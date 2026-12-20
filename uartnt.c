/*
 * SPDX-License-Identifier: Unlicense
 *
 * uartnt: tests 86Box's serial port through Windows 2000's own driver (serial.sys); the Linux half is uarthost.
 *   uartnt [COMn [BAUD [BLOCKS [NUMBER]]]]        default COM1 57600 20; NUMBER: the port has a modem, dial that first
 * 1. Speed: bytes sent by the guest, and 48 bytes coming at once from the host, must take 10 bit times each.
 * 2. Stress: blocks of random packets, the host streaming back in odd blocks; no stall, loss or driver error count is allowed.
 * The report goes to the console, to UARTNT.LOG in the current directory and to uarthost. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "packet.h"
#define BURST 48
#define BULK 32768
#define GET_STATS   CTL_CODE(FILE_DEVICE_SERIAL_PORT, 35, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define CLEAR_STATS CTL_CODE(FILE_DEVICE_SERIAL_PORT, 36, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG rx, tx, frame, overrun, queue, parity; } STATS;     /* SERIALPERF_STATS */

static HANDLE h, evw; static CRITICAL_SECTION cr;
static RX rx; static volatile int packets, knocked, quit; static volatile DWORD got;
static unsigned char raw[256]; static volatile int nraw; static double rawt[256];
static volatile int bulk, nb, wrongb; static double b0, b1;
static int baud = 57600, blocks = 20, fails, stalls, left; static DWORD errs; static unsigned short seq;
static char lg[60000]; static int nlg;

static double ms(void) { static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
static void out(const char *f, ...)
{
    char s[400]; va_list a; int n;
    va_start(a, f); n = vsprintf(s, f, a); va_end(a); printf("%s\n", s);
    if (nlg + n + 3 < sizeof lg) { memcpy(lg + nlg, s, n); nlg += n; lg[nlg++] = '\r'; lg[nlg++] = '\n'; }
}
static DWORD WINAPI reader(LPVOID p)
{
    unsigned char b[512]; DWORD n, i; OVERLAPPED o; double t;
    memset(&o, 0, sizeof o); o.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    while (!quit) {
        n = 0;
        if (!ReadFile(h, b, sizeof b, &n, &o) && (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(h, &o, &n, TRUE))) { Sleep(1); continue; }
        t = ms(); EnterCriticalSection(&cr);
        for (i = 0; i < n; i++) {
            if (packets) rxbyte(&rx, b[i]);
            else if (bulk) { if (!nb) b0 = t; b1 = t; if (b[i] != (unsigned char)nb) { wrongb++; nb = (nb & ~255) | b[i]; } nb++; }
            else if (b[i] == '?') knocked = 1;
            else if (nraw < sizeof raw) { rawt[nraw] = t; raw[nraw++] = b[i]; }
        }
        got += n; LeaveCriticalSection(&cr);
    }
    return 0;
}
static void comerr(void) { DWORD e = 0; COMSTAT c; ClearCommError(h, &e, &c); errs |= e; }
/* Send; returns ms taken, or -1 when nothing has left for 2 s. */
static double transmit(const void *p, DWORD n, const char *what)
{
    OVERLAPPED o; DWORD d = 0, e, last = ~0UL; COMSTAT c; double t0 = ms(), t = t0;
    memset(&o, 0, sizeof o); o.hEvent = evw; ResetEvent(evw);
    if (WriteFile(h, p, n, &d, &o)) return ms() - t0;
    if (GetLastError() != ERROR_IO_PENDING) { out("  WriteFile: error %lu", GetLastError()); fails++; return -1; }
    while (WaitForSingleObject(evw, 20) == WAIT_TIMEOUT) {
        ClearCommError(h, &e, &c); errs |= e;
        if (c.cbOutQue != last) { last = c.cbOutQue; t = ms(); }
        else if (ms() - t > 2000) {
            stalls++; left = last; GetCommModemStatus(h, &e);
            out("  STALL in %s: %lu of %lu bytes not sent (modem status %02lX, holding flags %lX)", what, last, n, e, *(DWORD *)&c & 0x7F);
            PurgeComm(h, PURGE_TXABORT); GetOverlappedResult(h, &o, &d, TRUE); return -1;
        }
    }
    t = ms(); if (!GetOverlappedResult(h, &o, &d, TRUE) || d != n) { out("  %s: %lu of %lu bytes written", what, d, n); fails++; }
    return t - t0;
}
static int setup(int b)
{
    DCB d; COMMTIMEOUTS t;
    memset(&d, 0, sizeof d); d.DCBlength = sizeof d; if (!GetCommState(h, &d)) return 0;
    d.BaudRate = b; d.ByteSize = 8; d.Parity = NOPARITY; d.StopBits = ONESTOPBIT; d.fBinary = 1; d.fParity = 0; d.fOutxCtsFlow = d.fOutxDsrFlow = 0;
    d.fDsrSensitivity = d.fOutX = d.fInX = d.fErrorChar = d.fNull = d.fAbortOnError = 0; d.fDtrControl = DTR_CONTROL_ENABLE; d.fRtsControl = RTS_CONTROL_ENABLE;
    memset(&t, 0, sizeof t); t.ReadIntervalTimeout = t.ReadTotalTimeoutMultiplier = MAXDWORD; t.ReadTotalTimeoutConstant = 100;
    return SetCommState(h, &d) && SetCommTimeouts(h, &t);
}
static void quiet(int t) { DWORD g; do { g = got; Sleep(t); } while (g != got); }
static void verdict(int ok, const char *f, ...) { char s[300]; va_list a; va_start(a, f); vsprintf(s, f, a); va_end(a); if (!ok) fails++; out("  %-76s %s", s, ok ? "ok" : "FAILED"); }

static void put(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void packet(unsigned char *p, int type, int b)
{
    int i;
    for (i = 4; i < PKT - 2; i++) p[i] = (unsigned char)(rand() >> 5);
    if (type != 'D') { put(p + 4, b); put(p + 6, blocks); put(p + 8, stalls); put(p + 10, left); put(p + 12, rx.good); put(p + 14, rx.lost); p[16] = p[17] = 0; p[18] = (unsigned char)errs; }
    seal(p, type, seq++);
}

int main(int argc, char **argv)
{
    static unsigned char block[PKT * PKTS_PER_BLOCK]; char port[32], what[40]; const char *com = argc > 1 ? argv[1] : "COM1";
    int i, j, b, bad; double t, sum, lo, hi, line, worst = 0; DWORD n, e; STATS st; OSVERSIONINFO v; FILE *f; HANDLE th; unsigned long l0;
    if (argc > 2) baud = atoi(argv[2]); if (argc > 3) blocks = atoi(argv[3]);
    v.dwOSVersionInfoSize = sizeof v; GetVersionEx(&v); out("uartnt: %s %d baud, Windows %lu.%lu.%lu %s", com, baud, v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, v.szCSDVersion);
    sprintf(port, "\\\\.\\%s", com); InitializeCriticalSection(&cr); evw = CreateEvent(NULL, TRUE, FALSE, NULL); ms();
    h = CreateFile(port, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE || !setup(9600)) { out("Cannot open %s: error %lu", com, GetLastError()); return 2; }
    SetupComm(h, 4096, 4096); PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR); SetThreadPriority(th = CreateThread(NULL, 0, reader, NULL, 0, &n), THREAD_PRIORITY_HIGHEST);
    if (argc > 4) {
        static const char *init[] = { "ATZ\r", "ATE0V1&C1&D2\r", "ATI\r", NULL };
        setup(baud); Sleep(2000);      /* a NO CARRIER from the last call may still come */
        for (i = 0; init[i]; i++) {
            nraw = 0; transmit(init[i], strlen(init[i]), "a modem command"); for (j = 0; j < 200 && !(nraw > 3 && strstr((char *)raw, "OK")); j++) Sleep(10);
            for (j = 0; j < nraw; j++) if (raw[j] < ' ') raw[j] = ' ';
            verdict(strstr((char *)raw, "OK") != NULL, "modem: %.*s -> %s", (int)strlen(init[i]) - 1, init[i], raw); memset((void *)raw, 0, sizeof raw);
        }
        nraw = 0; sprintf((char *)block, "ATDT%s\r", argv[4]); transmit(block, strlen((char *)block), "the dial command");
        for (j = 0; j < 6000 && !strstr((char *)raw, "CONNECT") && !strstr((char *)raw, "NO ") && !strstr((char *)raw, "BUSY"); j++) Sleep(10);
        Sleep(300); for (i = 0; i < nraw; i++) if (raw[i] < ' ') raw[i] = ' ';
        GetCommModemStatus(h, &e); verdict(strstr((char *)raw, "CONNECT") && (e & MS_RLSD_ON), "modem: dialled ->%s (carrier %s)", raw, e & MS_RLSD_ON ? "on" : "off");
        if (!strstr((char *)raw, "CONNECT")) goto end;
    }
    out("waiting for uarthost"); for (i = 0; i < 1200 && !knocked; i++) Sleep(100);
    if (!knocked) { out("uarthost did not answer\nRESULT: INCOMPLETE"); return 2; }
    DeviceIoControl(h, CLEAR_STATS, NULL, 0, NULL, 0, &n, NULL); comerr(); errs = 0;

    out("Speed");
    b = argc > 4 ? baud : 9600; lo = 288000.0 / b; hi = 480000.0 / b + 2;      /* first to last is 40 bytes or so: the driver hands over FIFO loads */
    for (i = 0; i < 3; i++) {
        nraw = 0; transmit("T", 1, "the request for a burst"); for (j = 0; j < 300 && nraw < BURST; j++) Sleep(10); Sleep(50);
        for (j = bad = 0; j < nraw; j++) bad += raw[j] != j;
        t = nraw ? rawt[nraw - 1] - rawt[0] : 0;
        verdict(nraw == BURST && !bad, "%d: %d of %d bytes from the host, %d wrong", b, nraw, BURST, bad);
        verdict(t >= lo && t <= hi, "  first to last arrival %.1f ms, want %.1f to %.1f", t, lo, hi);
    }
    memset(block, 'x', sizeof block);
    for (j = 0; j < 2; j++) {
        b = j ? baud : 9600; setup(b); n = j ? sizeof block : 512; line = n * 10000.0 / b; sum = 0; lo = 1e9; hi = 0;
        for (i = 0; i < 4; i++) {               /* ends when the driver has given the last bytes to the chip: up to 16 characters early, so time pairs */
            t = transmit(block, n, "a speed check"); if (t < 0) break;
            if (i) { sum += t; if (t < lo) lo = t; if (t > hi) hi = t; }
        }
        t = sum / 3; verdict(i == 4 && t > line * .97 && t < line * 1.05, "%d: %lu bytes sent in %.1f ms (%.1f to %.1f), %.2f bit times each, want 9.7 to 10.5", b, n, t, lo, hi, t / line * 10);
        t = ms(); l0 = stalls; for (i = 0; i < 100 && l0 == (unsigned long)stalls; i++) transmit("y", 1, "single-byte writes"); t = ms() - t;
        verdict(l0 == (unsigned long)stalls, "%d: %d writes of one byte, %.1f character times each", b, i, t / i * b / 10000);
    }
    out("Bulk: %d bytes from the host at %d baud", BULK, baud);
    for (j = 0; j < 2; j++) {
        quiet(200); DeviceIoControl(h, CLEAR_STATS, NULL, 0, NULL, 0, &n, NULL); nb = wrongb = 0; l0 = got; bulk = 1; transmit("L", 1, "the bulk request");
        line = BULK * 10000.0 / baud; t = ms();
        do { e = got; if (j) transmit(block, sizeof block, "sending during bulk receive"); else Sleep(500); } while ((got != e || ms() - t < 1500) && ms() - t < line * 3);
        Sleep(200); DeviceIoControl(h, GET_STATS, NULL, 0, &st, sizeof st, &n, NULL); comerr(); bulk = 0; t = b1 - b0;
        verdict(got - l0 == BULK && !wrongb, "%s: %lu bytes came, %d breaks in the sequence", j ? "while sending" : "alone", got - l0, wrongb);
        verdict(!st.overrun && !st.queue && !errs, "  driver: %lu in, overruns %lu, queue full %lu, CE_ %lX", st.rx, st.overrun, st.queue, errs);
        verdict(t > line * .95 && t < line * 1.05, "  took %.0f ms, %.0f ms at line speed", t, line); errs = 0;
    }
    DeviceIoControl(h, CLEAR_STATS, NULL, 0, NULL, 0, &n, NULL);
    out("Stress: %d baud, %d blocks of %d bytes", baud, blocks, (int)sizeof block);
    quiet(300); srand(GetTickCount()); packets = 1; rx.n = 0; line = sizeof block * 10000.0 / baud;
    for (b = 1; b <= blocks; b++) {
        quiet(300); l0 = rx.lost;
        for (i = 0; i < PKTS_PER_BLOCK; i++) packet(block + i * PKT, i ? 'D' : 'B', b);
        sprintf(what, "block %d (host %s)", b, b & 1 ? "streaming" : "only listening"); t = transmit(block, sizeof block, what); if (t > worst) worst = t;
        comerr(); if (rx.lost != l0) out("  block %d: %lu packets from the host lost", b, rx.lost - l0);
    }
    quiet(300); packet(block, 'E', blocks); transmit(block, PKT, "the last packet"); quiet(300); comerr();
    verdict(!stalls, "%d stalls; slowest block %.0f ms, %.0f ms at line speed", stalls, worst, line);
    verdict(rx.good && !rx.lost, "from the host %lu packets good, %lu lost", rx.good, rx.lost);
    memset(&st, 0, sizeof st); if (!DeviceIoControl(h, GET_STATS, NULL, 0, &st, sizeof st, &n, NULL)) out("  IOCTL_SERIAL_GET_STATS: error %lu", GetLastError());
    verdict(!errs && !st.overrun && !st.queue && !st.frame && !st.parity, "driver: %lu in, %lu out, overruns %lu, queue full %lu, framing %lu, CE_ %lX", st.rx, st.tx, st.overrun, st.queue, st.frame, errs);
    out("RESULT: %s (%d failed)", fails ? "FAILED" : "PASSED", fails);
end:
    if ((f = fopen("UARTNT.LOG", "wb")) != NULL) { fwrite(lg, 1, nlg, f); fclose(f); }
    e = crc16((unsigned char *)lg, nlg); lg[nlg] = 0; lg[nlg + 1] = (char)e; lg[nlg + 2] = (char)(e >> 8); lg[nlg + 3] = 4;
    transmit("\n#UARTLOG\n", 10, "the report"); transmit(lg, nlg + 4, "the report"); Sleep(500); quit = 1; WaitForSingleObject(th, 1000); CloseHandle(h);
    return fails != 0;
}
