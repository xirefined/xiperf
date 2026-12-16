/* x87sse: turns the x87 code of a loaded 32-bit module into SSE2 code while it runs.
   MIT licence, see LICENSE. One C file, no dependency but kernel32. 32-bit x86 Windows only. */
#ifndef X87SSE_H
#define X87SSE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct x87sse x87sse;

typedef struct x87sse_options {
    int pc24;        /* 1: the module runs with the FPU in single precision (Direct3D 8's setting): every
                           result is rounded to 24 bits, as the FPU does. 0: double precision (53 bits). */
    int float_range; /* 0: exact: values keep the FPU's wide exponent range between a load and a store.
                        1: faster, only with pc24: values are held as floats, so an intermediate result
                           above 3.4e38 becomes infinite and one below 1.2e-38 loses bits. */
    int plain_calls; /* 1: converted functions call each other only with the x87 convention (slower; for
                           finding faults). 0: they pass values in SSE registers where they can. */
    int count_strays; /* 1, for finding faults: each converted function counts the times it is entered with
                           something already on the x87 stack (see strays below). Costs two x87 instructions. */
    int keep_x87;    /* 1, for finding faults: the copies are written with their x87 code as it was. What still
                           goes wrong then comes from running a copy, not from the conversion. */
    int thread_check; /* Other threads run in the precision Windows gave them, not the module's. 0: functions that the
                           module's own thread routines reach by direct calls are left out. 1: they are converted, with a
                           check at the entry: only the thread that called x87sse_open runs the conversion, others run a
                           copy with the x87 code as it was. 2: the same for every function. */
    const uint32_t* exclude; /* addresses (from the module's base) of functions to leave alone, */
    uint32_t nexclude;       /* how many. A function that runs in a thread whose FPU is set otherwise belongs here. */
    const void* own; /* an address in the host's own DLL, or NULL. A function that holds the address of something outside the
                           module was patched, and isn't converted: the patch and what it leads to may go at any time. Those
                           that lead into this DLL are let through: it has to stay loaded. */
    void (*log)(const char* line, void* ctx);
    void* ctx;
} x87sse_options;

/* What is left of the x87 in a converted function: instructions in its code, by reason. */
enum {
    X87SSE_LEFT_SAVE,   /* a value the function keeps across a call, put on the x87 stack */
    X87SSE_LEFT_RESULT, /* a value taken back from the x87 stack: a call's result, or a kept value */
    X87SSE_LEFT_RETURN, /* its own result, put in st0 for its caller */
    X87SSE_LEFT_BRIDGE, /* an instruction SSE2 doesn't have (fsin, fpatan ...), and its operands */
    X87SSE_LEFT_WIDE,   /* arithmetic on a value that needs more than a double's 53 bits */
    X87SSE_LEFT_RARE,   /* ways that seldom run: about once in 2^29 operations, a float beyond an int's range,
                           a callee that is turned off */
    X87SSE_LEFT_KINDS
};

typedef struct x87sse_function {
    uint32_t rva;
    uint8_t* entry;      /* the original function */
    uint8_t* code;       /* its converted copy, or NULL */
    uint32_t code_size;  /* of the instructions; jump tables come after them */
    uint32_t table_size; /* bytes of jump tables after the code */
    uint32_t size;       /* bytes of original code it covers */
    uint32_t x87;        /* x87 instructions in it */
    uint32_t insns;
    uint32_t left[X87SSE_LEFT_KINDS];
    const char* why;     /* why it can't be converted or enabled, or NULL */
    int convertible;     /* the analysis found nothing against it */
    int leaf;            /* it calls nothing */
    int leaves;          /* values it leaves on the x87 stack for its caller: 0 or 1, -1 if that isn't certain */
    const volatile uint32_t* strays; /* with count_strays, else NULL: [0] entries with a value already on the x87 stack,
                            [1] the return address and [2] the FPU's status word at the last of them. A caller that
                            keeps a value on the stack across the call is counted too, and is no fault. */
    int on;
} x87sse_function;

/* Reads the module's headers and code, finds the functions and analyses them. Changes nothing.
   The module's code must be unpacked. Call it on the thread that runs the module's floating-point code.
   NULL if there's no .text, no memory, or this thread's FPU is in 64-bit precision. */
x87sse* x87sse_open(uint8_t* module_base, const x87sse_options* options);

/* The functions that have x87 instructions, by address. */
uint32_t x87sse_count(x87sse*);
const x87sse_function* x87sse_get(x87sse*, uint32_t i);
const x87sse_function* x87sse_find(x87sse*, uint32_t rva);

/* Writes the converted copy of one function (and of the converted functions it calls directly).
   Not yet in use. 1 if it is there. */
int x87sse_convert(x87sse*, uint32_t rva, x87sse_function* out);
/* Converts every function that can be and has at least min_x87 x87 instructions; returns how many. */
uint32_t x87sse_convert_all(x87sse*, uint32_t min_x87);

/* Puts the 5-byte jmp to the copy at the original entry, or takes it back. 1 if it's done. */
int x87sse_enable(x87sse*, uint32_t rva, int on);
/* The same for a list (rvas NULL: every converted function). The process's other threads are suspended while the
   jumps are written. A function that a thread is in the first bytes of is left as it is, and all are when a thread
   can't be looked at: call again. Returns how many are done. */
uint32_t x87sse_enable_list(x87sse*, const uint32_t* rvas, uint32_t n, int on);

/* Turns off every function whose original bytes changed since the module was read (something else patched
   it), or that relies on a read-only constant that changed; returns how many. Call it now and then. */
uint32_t x87sse_check(x87sse*);

/* p itself, unless it lies in a copy: then the place in the module it stands for. For code that compares return
   addresses with places in the module: what is called from a copy returns to the copy. Takes a fraction of a
   microsecond, from any thread, but not while functions are being converted. */
uint8_t* x87sse_original_address(x87sse*, const void* p);

/* Copies n bytes from the module as they would be without the jumps to the copies. What others have patched shows. For
   code that searches the module for patterns: a converted function starts with a jump. */
void x87sse_original_bytes(x87sse*, const void* from, void* to, size_t n);

/* 1 if the calling thread's FPU and SSE are set as the converted code needs: the precision pc24 says, rounding to
   nearest in both, denormals kept. Call it now and then on the thread that runs the module. */
int x87sse_state_ok(x87sse*);

/* All off, then everything is freed but the converted code and its constants, because a thread may still be in it.
   When a thread can't be suspended the functions stay on, and go on working; to be sure, turn them off first. */
void x87sse_close(x87sse*);

#ifdef __cplusplus
}
#endif
#endif
