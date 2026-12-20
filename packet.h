/*
 * SPDX-License-Identifier: Unlicense
 *
 * packet.h: the 32-byte packets that uarttest or uartnt (the guest) and uarthost (Linux) stream at each other.
 *   0  A5h
 *   1  type: 'D' random data, 'B' first packet of a block (with a report), 'E' end of the test (with a report)
 *   2  sequence number, 16 bits, low byte first
 *   4  26 bytes: random data, or a report padded with random data
 *  30  CRC-16 (CCITT) of bytes 1 to 29, low byte first
 * A report: 16-bit words, low byte first: block number, blocks in all, stalls so far, bytes left in the queue at the last
 * stall, packets received, packets lost or damaged, then a byte each: IER and LSR at the last stall, EV_ error flags seen. */
#define PKT 32
#define PKTS_PER_BLOCK 64                       /* a block is 2048 bytes */

static unsigned short crc16(const unsigned char *p, int n)
{
    unsigned short c = 0xFFFF;
    int i;
    while (n--) {
        c ^= (unsigned short)(*p++ << 8);
        for (i = 0; i < 8; i++) c = (unsigned short)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

/* Take packets out of a byte stream; resynchronises after loss. */
typedef struct { unsigned char b[PKT]; int n; unsigned short next; int started; unsigned long good, lost; } RX;

static int rxbyte(RX *r, unsigned char c)       /* 1: r->b holds a good packet */
{
    unsigned short s;
    int i;
    r->b[r->n++] = c;
    while (r->n && r->b[0] != 0xA5) {
shift:  for (i = 1; i < r->n; i++) r->b[i - 1] = r->b[i];
        r->n--;
    }
    if (r->n < PKT) return 0;
    if (crc16(r->b + 1, PKT - 3) != (unsigned short)(r->b[30] | r->b[31] << 8)) goto shift;
    s = (unsigned short)(r->b[2] | r->b[3] << 8);
    if (r->started) r->lost += (unsigned short)(s - r->next);
    r->started = 1; r->next = (unsigned short)(s + 1); r->good++; r->n = 0;
    return 1;
}

static void seal(unsigned char *p, int type, unsigned short seq)
{
    unsigned short c;
    p[0] = 0xA5; p[1] = (unsigned char)type; p[2] = (unsigned char)seq; p[3] = (unsigned char)(seq >> 8);
    c = crc16(p + 1, PKT - 3);
    p[30] = (unsigned char)c; p[31] = (unsigned char)(c >> 8);
}
