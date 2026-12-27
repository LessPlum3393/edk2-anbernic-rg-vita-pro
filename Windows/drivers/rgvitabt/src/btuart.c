/*
 * btuart.c - Rockchip RK3576 UART6, the wire to the Realtek Bluetooth radio
 *
 * See btuart.h for the register map and the split of work between the
 * interrupt handler and the pump.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "btuart.h"

#define BTUART_POOL_TAG 'pUbT'

//
// The register window is 8 bits wide.
//
#define BTUART_REG(u, off)  ((u)->Regs[(off)])

//
// How long a write waits for the holding register before it looks again.
//
#define BTUART_STALL_US     20

//
// The number of turns of the loop before a write gives up.  At 115200 baud a
// byte takes about 87 microseconds, so this is a timeout of a second.
//
#define BTUART_WRITE_TRIES  50000

VOID
NTAPI
BtUartDpc(
    WDFINTERRUPT Interrupt,
    WDFOBJECT    AssociatedObject
    )
/*++
Routine Description:

    Wakes the transport pump thread at DISPATCH_LEVEL.  KeSetEvent cannot
    be called from BtUartIsr (DIRQL).

--*/
{
    BT_UART_CONTEXT *Context;

    UNREFERENCED_PARAMETER(AssociatedObject);

    Context = BtUartGetContext(Interrupt);
    if ((Context != NULL) && (Context->WakeEvent != NULL)) {
        KeSetEvent(Context->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

BOOLEAN
NTAPI
BtUartIsr(
    WDFINTERRUPT Interrupt,
    ULONG        MessageID
    )
/*++
Routine Description:

    The UART interrupt handler for DesignWare 8250 (RK3576 UART6).  Reads IIR
    to distinguish pending interrupts, clears DW8250 BUSY_DETECT (0x07) via
    USR, drains the receive FIFO into the ring, and queues a DPC to wake the
    pump thread safely at DISPATCH_LEVEL.

--*/
{
    PBT_UART              Uart;
    UCHAR                 Iir;
    UCHAR                 Id;
    UCHAR                 Lsr;
    LONG                  Head;
    LONG                  Tail;
    ULONG                 Space;
    ULONG                 Count = 0;
    ULONG                 Iter;
    BOOLEAN               Handled = FALSE;
    BT_UART_CONTEXT      *Context;

    UNREFERENCED_PARAMETER(MessageID);

    Context = BtUartGetContext(Interrupt);
    if ((Context == NULL) || (Context->Uart == NULL)) {
        return FALSE;
    }
    Uart = Context->Uart;

    Head = ReadNoFence(&Uart->RxHead);
    Tail = ReadAcquire(&Uart->RxTail);
    Space = BTUART_RX_RING_SIZE - (ULONG) (Head - Tail);

    for (Iter = 0; Iter < 64; Iter++) {
        Iir = BTUART_REG(Uart, BTUART_IIR);
        Id = (UCHAR) (Iir & 0x0F);
        if ((Id & 0x01) != 0) {
            break;
        }

        Handled = TRUE;

        if (Id == 0x07) {
            //
            // DesignWare APB UART BUSY_DETECT: must read USR (0x7C) to clear,
            // otherwise a level-triggered interrupt storms forever.
            //
            (void) BTUART_REG(Uart, BTUART_USR);
            continue;
        }

        Lsr = BTUART_REG(Uart, BTUART_LSR);
        if ((Lsr & BTUART_LSR_ERRORS) != 0) {
            InterlockedIncrement(&Uart->ErrorCount);
        }

        if (Id == 0x00) {
            (void) BTUART_REG(Uart, BTUART_MSR);
            continue;
        }

        while ((Lsr & BTUART_LSR_DR) != 0) {
            UCHAR Byte = BTUART_REG(Uart, BTUART_RBR);
            if (Space > 0) {
                Uart->RxRing[(ULONG) Head & (BTUART_RX_RING_SIZE - 1)] = Byte;
                Head++;
                Space--;
                Count++;
            } else {
                InterlockedIncrement(&Uart->OverrunCount);
            }
            Lsr = BTUART_REG(Uart, BTUART_LSR);
            if ((Lsr & BTUART_LSR_ERRORS) != 0) {
                InterlockedIncrement(&Uart->ErrorCount);
            }
        }
    }

    if (Count != 0) {
        WriteRelease(&Uart->RxHead, Head);
        InterlockedExchangeAdd(&Uart->ByteCount, (LONG) Count);
        WdfInterruptQueueDpcForIsr(Interrupt);
    }

    return Handled;
}


NTSTATUS
BtUartCreate(
    _In_ WDFDEVICE        Device,
    _In_ PHYSICAL_ADDRESS Base,
    _In_ ULONG            Span,
    _Out_ PBT_UART       *Uart
    )
/*++
Routine Description:

    Map the UART registers.

Return Value:

    STATUS_SUCCESS, or the reason the hardware could not be set up.

--*/
{
    PBT_UART          Instance;
    PHYSICAL_ADDRESS  Physical = Base;

    UNREFERENCED_PARAMETER(Device);

    Instance = (PBT_UART) ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(BT_UART), BTUART_POOL_TAG);
    if (Instance == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Instance, sizeof(BT_UART));
    Instance->PhysBase = Base;
    Instance->Span     = Span;

    Instance->Regs = (volatile UCHAR *) MmMapIoSpace(Physical, Span, MmNonCached);
    if (Instance->Regs == NULL) {
        ExFreePoolWithTag(Instance, BTUART_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    *Uart = Instance;
    return STATUS_SUCCESS;
}


VOID
BtUartDelete(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Give the registers back.

Return Value:

    None.

--*/
{
    if (Uart == NULL) {
        return;
    }

    //
    // The interrupt is dropped before the registers are given back, so that
    // a handler cannot run against memory that is no longer there.
    //
    BtUartDisconnectInterrupt(Uart);

    if (Uart->Regs != NULL) {
        MmUnmapIoSpace(Uart->Regs, Uart->Span);
        Uart->Regs = NULL;
    }

    ExFreePoolWithTag(Uart, BTUART_POOL_TAG);
}


NTSTATUS
BtUartConnectInterrupt(
    _In_ PBT_UART                        Uart,
    _In_ WDFDEVICE                       Device,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource,
    _In_ PKEVENT                         WakeEvent
    )
/*++
Routine Description:

    Let the framework connect the interrupt the firmware described.  The
    framework knows the vector, the group and the affinity, so the driver
    does not have to.

Return Value:

    STATUS_SUCCESS, or the reason the interrupt could not be connected.

--*/
{
    WDF_INTERRUPT_CONFIG  Config;
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS              Status;
    BT_UART_CONTEXT      *Context;

    WDF_INTERRUPT_CONFIG_INIT(&Config, BtUartIsr, BtUartDpc);
    Config.InterruptTranslated = Resource;
    Config.ShareVector         = WdfTrue;
    Config.AutomaticSerialization = FALSE;

    //
    // The context of the interrupt object is where the handler finds the
    // UART it belongs to.
    //
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, BT_UART_CONTEXT);

    Status = WdfInterruptCreate(Device, &Config, &Attributes, &Uart->Interrupt);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Context = BtUartGetContext(Uart->Interrupt);
    if (Context == NULL) {
        WdfObjectDelete(Uart->Interrupt);
        Uart->Interrupt = NULL;
        return STATUS_UNSUCCESSFUL;
    }
    Context->Uart = Uart;
    Context->WakeEvent = WakeEvent;

    return STATUS_SUCCESS;
}


VOID
BtUartDisconnectInterrupt(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Drop the interrupt.

Return Value:

    None.

--*/
{
    if ((Uart != NULL) && (Uart->Interrupt != NULL)) {
        WdfObjectDelete(Uart->Interrupt);
        Uart->Interrupt = NULL;
    }
}


VOID
BtUartConfigure(
    _In_ PBT_UART Uart,
    _In_ ULONG    BaudRate,
    _In_ BOOLEAN  EvenParity
    )
/*++
Routine Description:

    Set the speed, the character format and the FIFO.

Return Value:

    None.

--*/
{
    ULONG   Divisor;
    ULONG   Wait;
    UCHAR   Lcr;

    //
    // Turn interrupts off and wait briefly for DesignWare UART idle (USR[0])
    // before touching LCR/DLAB; writing LCR while busy raises BUSY_DETECT.
    //
    BTUART_REG(Uart, BTUART_IER) = 0x00;
    for (Wait = 0; Wait < 200; Wait++) {
        if ((BTUART_REG(Uart, BTUART_USR) & 0x01) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }

    //
    // The divisor is the input clock over sixteen times the speed.
    //
    Divisor = BTUART_CLOCK_HZ / (16 * (BaudRate ? BaudRate : 115200));
    if (Divisor == 0) {
        Divisor = 1;
    }

    Lcr = BTUART_LCR_8BITS;
    if (EvenParity) {
        Lcr |= BTUART_LCR_PEN | BTUART_LCR_EP;
    }

    //
    // The divisor lives behind the same register as the interrupt enable,
    // so the latch has to be opened before it is written.
    //
    BTUART_REG(Uart, BTUART_LCR) = (UCHAR) (Lcr | BTUART_LCR_DLAB);
    BTUART_REG(Uart, BTUART_DLL) = (UCHAR) (Divisor & 0xFF);
    BTUART_REG(Uart, BTUART_DLH) = (UCHAR) ((Divisor >> 8) & 0xFF);
    BTUART_REG(Uart, BTUART_LCR) = Lcr;

    //
    // Clear the FIFOs and keep interrupts off until BtUartEnableReceive.
    //
    BTUART_REG(Uart, BTUART_FCR) = (UCHAR) (BTUART_FCR_ENABLE | BTUART_FCR_RCVRCLR | BTUART_FCR_XMITCLR);
    BTUART_REG(Uart, BTUART_IER) = 0x00;
    (void) BTUART_REG(Uart, BTUART_LSR);
    (void) BTUART_REG(Uart, BTUART_USR);

    //
    // The modem control register is left at its reset value by the
    // firmware, so the request to send is not asserted.  The radio sits on
    // the same lines as the console the firmware drives, and the three wire
    // transport does not use them, but a radio that watches the request to
    // send would stay quiet.  Asserting it costs nothing: the automatic
    // flow control bit of the FIFO control register stays off, so the
    // transmitter is never held off by the clear to send line.
    //
    BTUART_REG(Uart, BTUART_MCR) = (UCHAR) (BTUART_MCR_DTR | BTUART_MCR_RTS | BTUART_MCR_OUT2);
}


VOID
BtUartEnableReceive(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Turn on the receive interrupt.

Return Value:

    None.

--*/
{
    BTUART_REG(Uart, BTUART_IER) = BTUART_IER_ERBFI | BTUART_IER_ELSI;
}


VOID
BtUartDisableReceive(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Turn off the receive interrupt.

Return Value:

    None.

--*/
{
    BTUART_REG(Uart, BTUART_IER) = 0x00;
}


NTSTATUS
BtUartWrite(
    _In_ PBT_UART                    Uart,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG                      Length,
    _In_ ULONG                      TimeoutMs
    )
/*++
Routine Description:

    Write a buffer out, waiting for the holding register each time.

Return Value:

    STATUS_SUCCESS, or STATUS_TIMEOUT when the line does not drain.

--*/
{
    ULONG   i;
    ULONG   Tries;
    ULONG   TriesPerMs;

    //
    // The timeout is a hint; the loop below is what actually gives up.
    //
    TriesPerMs = (TimeoutMs ? TimeoutMs : 1000) * (1000 / BTUART_STALL_US);

    for (i = 0; i < Length; i++) {

        Tries = TriesPerMs;
        while ((BTUART_REG(Uart, BTUART_LSR) & BTUART_LSR_THRE) == 0) {
            if (Tries-- == 0) {
                return STATUS_TIMEOUT;
            }
            KeStallExecutionProcessor(BTUART_STALL_US);
        }

        BTUART_REG(Uart, BTUART_THR) = Data[i];
    }

    return STATUS_SUCCESS;
}


ULONG
BtUartRead(
    _In_  PBT_UART Uart,
    _Out_ UCHAR   *Buffer,
    _In_  ULONG    MaxLength
    )
/*++
Routine Description:

    Move bytes out of the receive ring.

Return Value:

    The number of bytes moved.

--*/
{
    LONG    Head;
    LONG    Tail;
    ULONG   Count = 0;

    Head = ReadAcquire(&Uart->RxHead);
    Tail = ReadNoFence(&Uart->RxTail);

    while ((Tail != Head) && (Count < MaxLength)) {
        Buffer[Count++] = Uart->RxRing[(ULONG) Tail & (BTUART_RX_RING_SIZE - 1)];
        Tail++;
    }

    WriteRelease(&Uart->RxTail, Tail);

    return Count;
}


BOOLEAN
BtUartDataAvailable(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Say whether the receive ring holds anything.

Return Value:

    TRUE when there is at least one byte.

--*/
{
    return (ReadAcquire(&Uart->RxHead) != ReadNoFence(&Uart->RxTail)) ? TRUE : FALSE;
}


VOID
BtUartFlush(
    _In_ PBT_UART Uart
    )
/*++
Routine Description:

    Throw away whatever is in the receive ring and in the hardware FIFO.

Return Value:

    None.

--*/
{
    volatile UCHAR  Discard;

    Uart->RxTail = Uart->RxHead;

    while ((BTUART_REG(Uart, BTUART_LSR) & BTUART_LSR_DR) != 0) {
        Discard = BTUART_REG(Uart, BTUART_RBR);
    }

    UNREFERENCED_PARAMETER(Discard);
}
