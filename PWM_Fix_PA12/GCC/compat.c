/* GCC support for the original CMSIS 1.30 header and a bounded 512-byte heap. */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>

uint32_t __get_PRIMASK(void)
{
    uint32_t mask;
    __asm volatile ("mrs %0, primask" : "=r" (mask));
    return mask;
}

void *_sbrk(ptrdiff_t increment)
{
    static uint64_t heap[64];
    static size_t used;
    unsigned char *base = (unsigned char *)heap;
    void *previous = base + used;
    if ((increment >= 0 && (size_t)increment > sizeof(heap) - used) ||
        (increment < 0 && (size_t)(-(increment + 1)) + 1u > used)) {
        errno = ENOMEM;
        return (void *)-1;
    }
    used = (size_t)((ptrdiff_t)used + increment);
    return previous;
}
