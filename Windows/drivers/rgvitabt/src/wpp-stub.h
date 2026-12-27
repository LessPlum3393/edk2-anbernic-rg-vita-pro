/*++

Module Name:

    wpp-stub.h

Abstract:

    The WPP tracing of the Microsoft "Bluetooth Serial HCI Bus Driver" sample
    is stubbed out here.

    The WPP preprocessor (tracewpp) and the WDK's wpp.h are not part of the
    WDK payload this repository builds against, and the sample's sources
    include the generated .tmh headers.  Rather than change the upstream
    sources, the .tmh headers in this directory are hand written stubs that
    pull in this file.

    The trace calls stay in the code, so the compiler still checks the
    message format and the arguments, but nothing is emitted.  The Windows
    Bluetooth stack does not need the trace; it is a diagnostic aid.

Environment:

    kernel mode only

--*/

#ifndef __WPP_STUB_H__
#define __WPP_STUB_H__

#include <evntrace.h>

//
// The trace levels.  They come from the WDK's wpp.h, which is not part of
// the payload this repository builds against.
//
#ifndef TRACE_LEVEL_NONE
#define TRACE_LEVEL_NONE       0
#define TRACE_LEVEL_CRITICAL   1
#define TRACE_LEVEL_ERROR      2
#define TRACE_LEVEL_WARNING    3
#define TRACE_LEVEL_INFO       4
#define TRACE_LEVEL_VERBOSE    5
#define TRACE_LEVEL_INFORMATION TRACE_LEVEL_INFO
#endif

//
// The control GUID machinery of the WDK's wpp.h.
//
// The sample declares one control GUID with a list of flags under it (see
// Debugdef.h).  The GUID value itself is only used by the real tracer, so
// the stub keeps the name and the flags and drops the value.
//
//
// The sample names the flags twice: DoTrace() takes the plain name
// (TFLAG_PNP) and the level macros of Debugdef.h take the prefixed one
// (WPP_BIT_TFLAG_PNP).  Both have to exist.
//
#define WPP_DEFINE_BIT(a) WPP_BIT_ ## a = 1, a = 1,

#define WPP_DEFINE_CONTROL_GUID(ControlGuidName, ControlGuid, ...) \
    __WPP_CONTROL_ ## ControlGuidName = 0, __VA_ARGS__

//
// The control GUID and the flags under it.  Debugdef.h defines the list,
// the real tracer turns it into the registration of the GUID.
//
enum {
    WPP_CONTROL_GUIDS
};

//
// The state of a control GUID.  The real one carries the level of every
// flag and the automatic logger context; the stub reports "nothing enabled".
//
typedef struct _WPP_CONTROL {
    ULONG Level;
    ULONG AutoLogContext;
    ULONG AutoLogVerboseEnabled;
} WPP_CONTROL, *PWPP_CONTROL;

#define WPP_CONTROL(ControlFlag) ((WPP_CONTROL){0, 0, 0})
#define WPP_LEVEL_ENABLED(Component) 0
#define WPP_LEVEL_LOGGER(Component) 0

#define WPP_INIT_TRACING(DriverObject, RegistryPath) \
    do { (void)(DriverObject); (void)(RegistryPath); } while (0)

#define WPP_CLEANUP(DriverObject) \
    do { (void)(DriverObject); } while (0)

//
// The trace call itself.  The message and its arguments stay in the code so
// that the compiler checks them, but the block is never entered.
//
// The message arrives as a parenthesised group, so it is handed to a helper
// macro that takes the format and the arguments apart again.
//
#define WPP_TRACE_MSG(fmt, ...) DbgPrintEx(0, 0, fmt, ##__VA_ARGS__)

#define DoTrace(LEVEL, FLAG, MSG, ...) \
    do { \
        if (0) { \
            (void)(LEVEL); \
            (void)(FLAG); \
            WPP_TRACE_MSG MSG; \
        } \
    } while (0)

#endif // __WPP_STUB_H__
