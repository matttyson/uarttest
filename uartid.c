/*
 * SPDX-License-Identifier: Unlicense
 *
 * uartid: which UART is at COM1 and COM2, and how deep is its receive FIFO (loopback, 9600 baud). */
#include <stdio.h>
#include <dos.h>
#include <conio.h>
static void wait(int ticks) { volatile unsigned long far *t = (volatile unsigned long far *)MK_FP(0x40, 0x6C); unsigned long e = *t + ticks; while (*t < e) ; }
int main(void)
{
    static unsigned p[2] = { 0x3F8, 0x2F8 };
    int i, n, k, scr, iir;
    unsigned B;
    for (i = 0; i < 2; i++) {
        B = p[i];
        outp(B + 7, 0x5A); scr = inp(B + 7) == 0x5A; outp(B + 7, 0xA5); scr &= inp(B + 7) == 0xA5;
        outp(B + 3, 0x83); outp(B, 12); outp(B + 1, 0); outp(B + 3, 3); outp(B + 1, 0);
        outp(B + 2, 0xC7); iir = inp(B + 2);
        outp(B + 4, 0x10);
        for (k = 0; k < 20; k++) { for (n = 0; n < 30000 && !(inp(B + 5) & 0x20); n++) ; outp(B, k); }
        wait(3);
        for (n = 0; n < 99 && (inp(B + 5) & 1); n++) inp(B);
        outp(B + 4, 0); outp(B + 2, 0);
        printf("%03X: scratch %s, IIR with FIFO on %02X, receive depth %d -> %s\n", B, scr ? "yes" : "no", iir, n,
            (iir & 0xC0) == 0xC0 && iir != 0xFF ? "16550A" : iir == 0xFF ? "nothing" : scr ? "16450" : "8250");
    }
    return 0;
}
