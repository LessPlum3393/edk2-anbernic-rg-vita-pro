/*
 * btuart.h - Rockchip RK3576 UART6, the wire to the Realtek Bluetooth radio
 *
 * The RG Vita Pro carries a Realtek RTL8852BE combo chip whose Bluetooth
 * part hangs off UART6 (0x2AD90000, GIC SPI 82, which is GSIV 114).  The
 * firmware enables the UART6 clocks and muxes the pins at boot, in
 * Platform/Anbernic/RGVitaPro/Library/RockchipPlatformLib/RgVitaProBluetooth.c,
 * so the block is already running when Windows starts.
 *
 * The block is the DesignWare 8250 compatible UART the firmware drives for
 * its own console (Silicon/Rockchip/Library/Dw8250SerialPortLib), so the
 * register map below is the one that code already proves out on this board:
 *
 *   0x00  THR / RBR / DLL   transmit holding, receive buffer, divisor low
 *   0x04  IER / DLH         interrupt enable, divisor high
 *   0x08  IIR / FCR         interrupt identification, FIFO control
 *   0x0c  LCR              line control
 *   0x10  MCR              modem control
 *   0x14  LSR              line status
 *   0x18  MSR              modem status
 *   0x1c  SCR              scratch
 *   0x7c  USR              user status (DesignWare specific)
 *
 * The receive side is interrupt driven: the interrupt handler moves bytes
 * from the FIFO into a ring, and the transport pump drains the ring.  The
 * transmit side is polled from the pump thread, which runs at PASSIVE_LEVEL,
 * because a Bluetooth command is a couple of hundred bytes and the link is
 * slow enough that waiting for the holding register is cheaper than the
 * bookkeeping an interrupt driven transmitter would need.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef BTUART_H
#define BTUART_H

#include <ntddk.h>
#include <wdf.h>

//
// Register offsets.
//
#define BTUART_RBR          0x00
#define BTUART_THR          0x00
#define BTUART_DLL          0x00
#define BTUART_IER          0x04
#define BTUART_DLH          0x04
#define BTUART_IIR          0x08
#define BTUART_FCR          0x08
#define BTUART_LCR          0x0C
#define BTUART_MCR          0x10
#define BTUART_LSR          0x14
#define BTUART_MSR          0x18
#define BTUART_SCR          0x1C
#define BTUART_USR          0x7C

//
// Line status register.
//
#define BTUART_LSR_DR       0x01    /* data ready */
#define BTUART_LSR_OE       0x02    /* overrun error */
#define BTUART_LSR_PE       0x04    /* parity error */
#define BTUART_LSR_FE       0x08    /* framing error */
#define BTUART_LSR_BI       0x10    /* break interrupt */
#define BTUART_LSR_THRE     0x20    /* transmit holding register empty */
#define BTUART_LSR_TEMT     0x40    /* transmitter empty */
#define BTUART_LSR_ERRORS   (BTUART_LSR_OE | BTUART_LSR_PE | BTUART_LSR_FE | BTUART_LSR_BI)

//
// Interrupt enable register.  Only the receive data and the line status
// sources are enabled: the DesignWare "busy" interrupt is not wanted, and
// the transmitter is polled.
//
#define BTUART_IER_ERBFI    0x01    /* received data available */
#define BTUART_IER_ELSI     0x04    /* receiver line status */

//
// Line control register.
//
#define BTUART_LCR_DLAB     0x80    /* divisor latch access */
#define BTUART_LCR_EP       0x10    /* even parity */
#define BTUART_LCR_PEN      0x08    /* parity enable */
#define BTUART_LCR_1STOP    0x00    /* one stop bit */
#define BTUART_LCR_8BITS    0x03    /* eight data bits */

//
// Modem control register.  The three wire transport of the radio does not
// use these lines, but the request to send is asserted anyway, so that a
// radio that watches it is not silenced.
//
#define BTUART_MCR_DTR      0x01
#define BTUART_MCR_RTS      0x02
#define BTUART_MCR_OUT2     0x08

//
// FIFO control register.  The receive trigger level is left at one byte so
// that a short H5 packet does not sit in the FIFO waiting for more data.
//
#define BTUART_FCR_ENABLE   0x01
#define BTUART_FCR_RCVRCLR  0x02
#define BTUART_FCR_XMITCLR  0x04

//
// The receive ring.  A power of two so that the index is a mask.
//
#define BTUART_RX_RING_SIZE 4096

//
// The UART input clock.  The firmware routes the 24 MHz crystal to UART6
// (CRU_CLKSEL_CON(65) = xin24m, divide by one), so the divisor is
// clock / (16 * baud).
//
#define BTUART_CLOCK_HZ     24000000

typedef struct _BT_UART BT_UART, *PBT_UART;

//
// The interrupt handler needs to find the UART it belongs to.  The UART is
// kept in the context of the interrupt object.  The context also holds the
// event the handler wakes, so that a packet the radio sends is picked up by
// the transport at once instead of at the next poll.
//
typedef struct _BT_UART_CONTEXT {
    PBT_UART Uart;
    PKEVENT  WakeEvent;
} BT_UART_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BT_UART_CONTEXT, BtUartGetContext);

struct _BT_UART {
    //
    // The register window.  The registers are 8 bits wide.
    //
    volatile UCHAR *Regs;

    PHYSICAL_ADDRESS  PhysBase;
    ULONG             Span;

    //
    // The interrupt the UART raises for received data.  The framework owns
    // it, so all that is needed here is the handle.
    //
    WDFINTERRUPT      Interrupt;

    //
    // Receive ring.  RxHead is written by the interrupt handler, RxTail by
    // the consumer; both count up and are never wrapped, so the number of
    // bytes in the ring is RxHead - RxTail.
    //
    UCHAR             RxRing[BTUART_RX_RING_SIZE];
    volatile LONG    RxHead;
    volatile LONG    RxTail;

    //
    // Counters, for the driver log and for the health of the link.
    //
    volatile LONG    ErrorCount;
    volatile LONG    OverrunCount;
    volatile LONG    ByteCount;
};

NTSTATUS
BtUartCreate(
    _In_ WDFDEVICE        Device,
    _In_ PHYSICAL_ADDRESS Base,
    _In_ ULONG            Span,
    _Out_ PBT_UART       *Uart
    );

VOID
BtUartDelete(
    _In_ PBT_UART Uart
    );

//
// Connect the interrupt the firmware described.  The descriptor is the one
// from the translated resource list of the device.  The event is the one the
// handler wakes when the radio sends something.
//
NTSTATUS
BtUartConnectInterrupt(
    _In_ PBT_UART                     Uart,
    _In_ WDFDEVICE                    Device,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource,
    _In_ PKEVENT                      WakeEvent
    );

VOID
BtUartDisconnectInterrupt(
    _In_ PBT_UART Uart
    );

//
// Program the divisor for the requested speed and enable the FIFO.
//
VOID
BtUartConfigure(
    _In_ PBT_UART Uart,
    _In_ ULONG    BaudRate,
    _In_ BOOLEAN  EvenParity
    );

VOID
BtUartEnableReceive(
    _In_ PBT_UART Uart
    );

VOID
BtUartDisableReceive(
    _In_ PBT_UART Uart
    );

//
// Write Length bytes, waiting for the holding register to drain.  Returns
// STATUS_TIMEOUT when the line does not drain in time.
//
NTSTATUS
BtUartWrite(
    _In_ PBT_UART                    Uart,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG                      Length,
    _In_ ULONG                      TimeoutMs
    );

//
// Move up to MaxLength bytes out of the receive ring.  Returns the number of
// bytes moved.
//
ULONG
BtUartRead(
    _In_  PBT_UART Uart,
    _Out_ UCHAR   *Buffer,
    _In_  ULONG    MaxLength
    );

//
// TRUE when at least one byte is waiting in the receive ring.
//
BOOLEAN
BtUartDataAvailable(
    _In_ PBT_UART Uart
    );

//
// Discard whatever is in the receive ring and the hardware FIFO.
//
VOID
BtUartFlush(
    _In_ PBT_UART Uart
    );

#endif /* BTUART_H */
