#include "board.h"
#include "osal.h"
#include <new>
#include <stddef.h>
#include <stdint.h>

typedef void (*init_fn_t)(void);

extern init_fn_t __ctors_start[];
extern init_fn_t __ctors_end[];
extern init_fn_t __init_array_start[];
extern init_fn_t __init_array_end[];

namespace std {
const nothrow_t nothrow = {};
}

void *__dso_handle = nullptr;

extern "C" int __cxa_atexit(void (*func)(void *), void *arg, void *dso)
{
    (void)func;
    (void)arg;
    (void)dso;
    return 0;
}

extern "C" void __cxa_pure_virtual(void)
{
    board_panic_loop();
}

static void run_fn_table(init_fn_t *begin, init_fn_t *end)
{
    for (init_fn_t *fn = begin; fn < end; ++fn) {
        uintptr_t addr = (uintptr_t)(*fn);
        if (addr != 0U && addr != (uintptr_t)-1) {
            (*fn)();
        }
    }
}

extern "C" void cpp_run_init_array(void)
{
    run_fn_table(__ctors_start, __ctors_end);
    run_fn_table(__init_array_start, __init_array_end);
}

void *operator new(size_t size)
{
    return malloc(size ? size : 1U);
}

void *operator new[](size_t size)
{
    return malloc(size ? size : 1U);
}

void *operator new(size_t size, const std::nothrow_t &) noexcept
{
    return malloc(size ? size : 1U);
}

void *operator new[](size_t size, const std::nothrow_t &) noexcept
{
    return malloc(size ? size : 1U);
}

void operator delete(void *ptr) noexcept
{
    free(ptr);
}

void operator delete[](void *ptr) noexcept
{
    free(ptr);
}

void operator delete(void *ptr, size_t size) noexcept
{
    (void)size;
    free(ptr);
}

void operator delete[](void *ptr, size_t size) noexcept
{
    (void)size;
    free(ptr);
}
