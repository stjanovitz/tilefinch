/* 64-bit atomic shims for 32-bit PSP (MIPS Allegrex).

   MIPS32 has no native 8-byte atomics, and the SDK's libatomic drags in
   a pthread-backed gthread layer. Suspend interrupts around each 64-bit
   read-modify-write and issue a hardware sync barrier so multi-threaded
   shipping builds cannot tear 64-bit accesses or break CAS/ordering. */

#include <pspkernel.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

uint64_t __atomic_load_8(const volatile void *pointer, int memorder)
{
    (void) memorder;
    unsigned int intr = sceKernelCpuSuspendIntr();
    uint64_t value = *(const volatile uint64_t *) pointer;
    __asm__ volatile ("sync" ::: "memory");
    sceKernelCpuResumeIntr(intr);
    return value;
}

void __atomic_store_8(volatile void *pointer, uint64_t value, int memorder)
{
    (void) memorder;
    unsigned int intr = sceKernelCpuSuspendIntr();
    __asm__ volatile ("sync" ::: "memory");
    *(volatile uint64_t *) pointer = value;
    __asm__ volatile ("sync" ::: "memory");
    sceKernelCpuResumeIntr(intr);
}

uint64_t __atomic_exchange_8(volatile void *pointer, uint64_t value,
                             int memorder)
{
    (void) memorder;
    unsigned int intr = sceKernelCpuSuspendIntr();
    uint64_t previous = *(volatile uint64_t *) pointer;
    *(volatile uint64_t *) pointer = value;
    __asm__ volatile ("sync" ::: "memory");
    sceKernelCpuResumeIntr(intr);
    return previous;
}

bool __atomic_compare_exchange_8(volatile void *pointer, void *expected,
                                 uint64_t desired, bool weak,
                                 int success_memorder, int failure_memorder)
{
    (void) weak; (void) success_memorder; (void) failure_memorder;
    uint64_t wanted = 0;
    memcpy(&wanted, expected, sizeof(wanted));
    unsigned int intr = sceKernelCpuSuspendIntr();
    uint64_t current = *(volatile uint64_t *) pointer;
    bool exchanged = current == wanted;
    if (exchanged) {
        *(volatile uint64_t *) pointer = desired;
        __asm__ volatile ("sync" ::: "memory");
    }
    sceKernelCpuResumeIntr(intr);
    if (!exchanged) memcpy(expected, &current, sizeof(current));
    return exchanged;
}

#define PSP_ATOMIC_FETCH_OP(name, expression)                               \
    uint64_t __atomic_fetch_##name##_8(volatile void *pointer,              \
                                       uint64_t value, int memorder)        \
    {                                                                       \
        (void) memorder;                                                    \
        unsigned int intr = sceKernelCpuSuspendIntr();                      \
        uint64_t previous = *(volatile uint64_t *) pointer;                 \
        *(volatile uint64_t *) pointer = (expression);                      \
        __asm__ volatile ("sync" ::: "memory");                             \
        sceKernelCpuResumeIntr(intr);                                       \
        return previous;                                                    \
    }

PSP_ATOMIC_FETCH_OP(add, previous + value)
PSP_ATOMIC_FETCH_OP(sub, previous - value)
PSP_ATOMIC_FETCH_OP(and, previous & value)
PSP_ATOMIC_FETCH_OP(or, previous | value)
PSP_ATOMIC_FETCH_OP(xor, previous ^ value)
