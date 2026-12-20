/*
 * SPDX-License-Identifier: Unlicense
 *
 * uarthost: the Linux half of uarttest (Windows 3.1) and uartnt (Windows 2000).
 *   uarthost /dev/pts/N | PIPE PATH [SECONDS TO WAIT]
 * Give it the pty 86Box names ("Virtual Console", "Create pseudoterminal") or the path given to 86Box's "Named Pipe" (it adds .in/.out).
 * It answers the receive speed check, streams packets in odd blocks, checks the guest's packets and prints the guest's report.
 * Run 86Box at normal speed, not fast forward.  Exit status: 0 passed, 1 failed or incomplete, 2 no answer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
#include <termios.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/random.h>
#include "packet.h"
#define BURST 48                                /* as in uarttest.c */

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static char pin[4096], pout[4096];              /* named pipes: 86Box reads PATH.in and writes PATH.out */

static int openpipes(const char *path)          /* returns the end to read from */
{
    int n = strlen(path);
    if (n > 3 && !strcmp(path + n - 3, ".in")) n -= 3;
    else if (n > 4 && !strcmp(path + n - 4, ".out")) n -= 4;
    if (n > (int)sizeof pin - 5) { errno = ENAMETOOLONG; return -1; }
    sprintf(pin, "%.*s.in", n, path); sprintf(pout, "%.*s.out", n, path);
    if (mkfifo(pin, 0666) && errno != EEXIST) return -1;
    if (mkfifo(pout, 0666) && errno != EEXIST) return -1;
    return open(pout, O_RDONLY | O_NONBLOCK);
}

int main(int argc, char **argv)
{
    static const char mark[] = "\n#UARTLOG\n";
    static char text[65536];
    const char *pty = argc > 1 ? argv[1] : getenv("PTY");
    double wait = argc > 2 ? atof(argv[2]) : 300, t0 = now(), last = 0, sent = 0;
    unsigned char buf[4096], out[PKT], burst[BURST];
    enum { KNOCK, CHIP, STRESS, LOG } phase = KNOCK;
    int fd, fo, n, i, m = 0, nt = 0, tail = 0, tcrc = 0, pos = PKT, inblock = 0, quiet = 0, stalls = 0, stream = 1, cur = 0, got = 0, bulk = 0, sentb = 0;
    unsigned short seq = 0;
    struct stat st; struct termios tio;
    RX rx = { .n = 0 };

    setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
    for (i = 0; i < BURST; i++) burst[i] = i;
    if (pty && !stat(pty, &st) && S_ISCHR(st.st_mode)) fo = fd = open(pty, O_RDWR | O_NOCTTY | O_NONBLOCK);
    else { fd = pty ? openpipes(pty) : -1; fo = -1; }
    if (fd < 0) { fprintf(stderr, "usage: uarthost /dev/pts/N | PIPE PATH [SECONDS TO WAIT]: %s\n", pty ? strerror(errno) : "no pty or pipe"); return 2; }
    if (!tcgetattr(fd, &tio)) { cfmakeraw(&tio); tcsetattr(fd, TCSANOW, &tio); }
    printf("waiting for uarttest on %s\n", *pin ? pout : pty);
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        double t = now();
        if (phase == KNOCK) {
            if (t - t0 > wait) { printf("NO ANSWER from the guest\n"); return 2; }
            if (t - sent > 1) {
                /* 86Box must have .in open first. Never open it for reading here: 86Box would take that for another 86Box */
                if (fo < 0) fo = open(pin, O_WRONLY | O_NONBLOCK);
                if (fo >= 0 && write(fo, "?", 1) != 1 && errno == EPIPE && *pin) { close(fo); fo = -1; }
                sent = t;
            }
        } else if (phase == STRESS && t - last > 1 && !quiet) {
            quiet = 1;
            if (got) { stalls++; printf("silence for 1 s: %d of the %d bytes of block %d have come\n", got, PKT * PKTS_PER_BLOCK, cur + 1); stream = 1; cur++; got = 0; }
        } else if (t - last > 60) { printf("FAILED: nothing from the guest for 60 s\n"); return 1; }
        poll(&p, 1, bulk ? 1 : pos < PKT ? 5 : 100);
        if (bulk) {                             /* as fast as 86Box takes them */
            unsigned char s[1024]; int k = bulk < (int)sizeof s ? bulk : (int)sizeof s;
            for (i = 0; i < k; i++) s[i] = sentb + i;
            if ((k = write(fo, s, k)) > 0) { sentb += k; bulk -= k; last = now(); }
        }
        n = read(fd, buf, sizeof buf);
        if (n < 0 && errno != EAGAIN && errno != EIO) { perror(pty); return 2; }
        if (n <= 0) { if (p.revents & POLLHUP) usleep(100000); n = 0; }
        if (n) { last = now(); quiet = 0; }
        for (i = 0; i < n; i++) {
            unsigned char c = buf[i];
            if (phase == LOG) {
                if (!tail) { if (c) { if (nt < (int)sizeof text) text[nt++] = c; } else tail = 1; }
                else if (tail++ < 3) tcrc |= c << 8 * (tail - 2);
                else {
                    int ok = tcrc == crc16((unsigned char *)text, nt), pass;
                    text[nt < (int)sizeof text ? nt : (int)sizeof text - 1] = 0; pass = ok && strstr(text, "RESULT: PASSED") && !rx.lost && !stalls;
                    printf("\n---- report from the guest%s ----\n", ok ? "" : " (DAMAGED on the way)");
                    for (i = 0; i < nt; i++) if (text[i] != '\r') putchar(text[i]);
                    printf("---- Linux side: %lu packets good, %lu lost, %d silences ----\n%s\n", rx.good, rx.lost, stalls,
                           pass ? "PASSED" : strstr(text, "RESULT: INCOMPLETE") && ok ? "INCOMPLETE" : "FAILED");
                    return !pass;
                }
                continue;
            }
            m = c == (unsigned char)mark[m] ? m + 1 : c == '\n';
            if (m == 10) { phase = LOG; continue; }
            if (phase < STRESS) {
                if (c == 0xA5) phase = STRESS;
                else { if (c == 'T') { if (write(fo, burst, BURST) != BURST) perror("write"); printf("sent %d bytes at once\n", BURST); phase = CHIP; }
                       else if (c == 'L' && phase == CHIP) { bulk = 32768; sentb = 0; printf("sending %d bytes in bulk\n", bulk); }
                       continue; }
            }
            got++;
            if (!rxbyte(&rx, c)) continue;
            if (rx.b[1] == 'D') { if (++inblock == PKTS_PER_BLOCK) { stream = !(cur & 1); got = 0; } continue; }
            inblock = 1; cur = rx.b[4] | rx.b[5] << 8; if (rx.b[1] == 'E') got = 0;
        }
        /* Random data back, at most 8 bytes every 5 ms, so that the stress part does not depend on the receive speed. */
        if (phase == STRESS && (stream ? n > 0 : pos < PKT) && now() - sent >= 0.005) {    /* when told to stop: finish the packet */
            for (i = 0; i < 8 && (stream ? i < n : pos < PKT); i++) {
                if (pos == PKT) { if (getrandom(out, PKT, 0) != PKT) return 2; seal(out, 'D', seq++); pos = 0; }
                if (write(fo, out + pos, 1) != 1) break;
                pos++;
            }
            sent = now();
        }
    }
}
