# uarttest: tests for 86Box's serial port

Programs that run inside an 86Box machine and check its emulated 16550A UART: transmit interrupts, transmit and receive speed, FIFO overruns,
and reliable transfers through the Windows drivers.

| Program | Runs on | Checks |
|---|---|---|
| `UARTID.EXE` | DOS, 8088 and up | Which UART COM1 and COM2 have (8250, 16450, 16550A), and how deep the receive FIFO is |
| `UARTTEST.EXE` | Windows 3.1 in standard mode, 286 and up | The chip itself, then a stress test through Windows' `COMM.DRV` |
| `UARTNT.EXE` | Windows 2000 | Speed, bulk transfer and a stress test through Windows' `serial.sys` |
| `uarthost` | Linux | The other end of the line for `UARTTEST` and `UARTNT` |

To get the guest programs into the machine, `make uarttest.img` puts them on a floppy image (Linux, needs mtools).

## Running them

`UARTID` needs nothing but DOS: run `UARTID`.

For the other two:

1. Give the machine a 16550A. If it has no serial ports of its own, choose a serial board with one (`serial_board` under `[Ports (COM & LPT)]`).
2. Connect the port to the host: on the Ports page choose "Virtual Console" with a pseudoterminal, or "Named Pipe". In `86box.cfg`, for COM1 and a pseudoterminal:

   ```ini
   [Ports (COM & LPT)]
   serial1_device = stdio

   [Virtual Console (COM) #1]
   mode = 1
   ```
3. Start the machine at normal speed, not fast forward.
4. On the host, run `./uarthost /dev/pts/N` with the pseudoterminal 86Box names, or `./uarthost PATH` with the path given to the named pipe.
5. In the guest, with `uarttest.img` in drive A:
   - Windows 3.1, from DOS: `WIN /S A:\UARTTEST.EXE COM1 57600 20`
   - Windows 2000: `A:\UARTNT COM1 57600 20`

   The arguments are port, baud rate and number of 2048-byte blocks. Those shown are the defaults.

The result is PASSED, FAILED or INCOMPLETE. The report appears in `uarthost` and is saved as `UARTTEST.LOG` or `UARTNT.LOG` in the guest.
`uarthost` exits with 0 only if everything passed.

`uarthost` only runs on Linux. Without it, `UARTTEST` still checks the chip in loopback mode, waits two minutes for the host, skips the rest
and reports INCOMPLETE if nothing failed.

## What UARTTEST checks

With the UART in loopback mode at 9600 baud, against the NS16550A data sheet:

- One transmit interrupt per transmission, at the right time, with the FIFO off and on
- Characters follow each other without a gap
- Writing to the transmit register clears a pending transmit interrupt (IIR and LSR)
- Every receive FIFO overrun is reported, with a line status interrupt, and reading the LSR clears it

With the host:

- 48 bytes sent at once by the host arrive one character time (10 bit times) apart, and none are lost, even when the guest reads slowly
- Stress: random packets with a CRC go through `COMM.DRV`, while the host sends packets back during every other block. A stall, a lost packet or a driver error fails the test.

A failed chip check is followed by its register trace. A stall is followed by the state of the UART and of the driver's queues.

## Results

Measured on 2026-12-20 with two builds of 86Box on Linux:

- **Before**: upstream `2c2eca2b4` plus the 16550A serial board, which the 286 needs. The board has since been merged
  ([#10081](https://github.com/86Box/86Box/pull/10081)).
- **After**: the same plus the fixes to `serial_ns8250.c` in [#10086](https://github.com/86Box/86Box/pull/10086):
  1. 16550 FIFO mode: a write to THR clears the THRE interrupt in the IIR
  2. 16550 FIFO mode: one THRE interrupt, delayed for single bytes
  3. 8250/16450: no second THRE interrupt when a character ends
  4. No gap between transmitted characters
  5. Bytes from the host arrive at the line's speed
  6. 16550 FIFO mode: report every overrun, not only the first
  7. 16550 FIFO mode: an overrun raises the line status interrupt

| Machine | Guest | Baud | Before | After |
|---|---|---|---|---|
| FlyTech 386SX-33, onboard 16550A, COM1 | Windows 3.1 | 57600 | FAILED: 9 of 20 blocks stalled, 201 of 1281 packets lost | PASSED |
| AMI 286-16, 16550A serial board, COM2 | Windows 3.1 | 57600 | FAILED: 16 of 20 blocks stalled, 575 of 1281 packets lost | PASSED |
| ASUS P/I-P55T2P4, Pentium MMX 233, COM1 | Windows 2000 SP4 | 57600, 115200 | FAILED: wrong speed, no data lost | PASSED |

The packets counted as lost are the ones Windows still had to send when it stalled; the test then drops them.

The chip checks on the 386SX-33. Times are in bit times at 9600 baud; the test also allows for the guest's polling time.

| Check | Expected | Before | After |
|---|---|---|---|
| Interrupts for one transmission | 1 | 2 | 1 |
| FIFO on, 1 byte: interrupt after | 10 | 2.3 | 11.1 |
| FIFO off, 9 bytes: all sent after | 91 | 102.9 | 92.0 |
| FIFO on, 16 bytes: all sent after | 161 | 189.9 | 162.0 |
| IIR after a write to the THR | 01 | 02 | 01 |
| IIR after a FIFO overrun | 06 | 01 | 06 |
| Second and third overrun reported in the LSR | yes | no | yes |
| Time per byte from the host | 10 | 0.9 | 9.9 |
| 48 bytes from the host, read slowly: received | 48 | 25 | 48 |

Windows 2000 is fast enough never to stall, so only the speed fixes (4 and 5) show there. `UARTID` on an 8088 XT (After build) recognises the
8250, 16450 and 16550A boards.

In earlier runs of an unpatched build, 1 packet of 1281 was lost in one of five Windows 2000 runs. The cause was not found.

The branch of #10086 itself (`802b4075b`) then passed all 16 runs: 5 on the 386, 5 on the 286 and 6 on Windows 2000.

Full output of the before and after runs is in `results/`.

## Building

The guest programs are in the repository ready to run. To build them you need only the Windows Server 2003 SP1 DDK (3790.1830). It has a 32-bit compiler and
Microsoft C/C++ 8.00c, the 16-bit compiler of Visual C++ 1.5x, with the 16-bit libraries for Windows and DOS.

- Windows: `C:\WINDDK\3790.1830\bin\x86\nmake DDK=C:\WINDDK\3790.1830`
- Linux, with wine: `make guest DDK=/path/to/3790.1830`

The Linux way is the tested one. `make` alone builds `uarthost`.

## Licence and authorship

Public domain (the Unlicense), see `LICENSE`. Written with the help of Claude (Anthropic).
