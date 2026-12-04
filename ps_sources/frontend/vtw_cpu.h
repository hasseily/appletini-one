#ifndef VTW_CPU_H
#define VTW_CPU_H

#include <stdint.h>

/* Preserve the CPU used by older profiles until the user picks one. */
typedef enum {
    VTW_CPU_DEFAULT = 0,
    VTW_CPU_65C02,
    VTW_CPU_65816
} vtw_cpu_t;

static inline const char *vtw_cpu_name(vtw_cpu_t cpu)
{
    switch (cpu) {
    case VTW_CPU_65C02: return "65C02";
    case VTW_CPU_65816: return "65816";
    default: return "default";
    }
}

static inline vtw_cpu_t vtw_cpu_effective(vtw_cpu_t requested,
                                          uint8_t onee,
                                          uint8_t iigs)
{
    if (onee == 0U && iigs != 0U) {
        return VTW_CPU_65816;
    }
    if (requested == VTW_CPU_65C02 || requested == VTW_CPU_65816) {
        return requested;
    }
    return onee != 0U ? VTW_CPU_65816 : VTW_CPU_65C02;
}

#endif
