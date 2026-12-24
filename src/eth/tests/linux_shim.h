/* The few kernel definitions mlx5_ifc.h needs to compile outside Linux. */
#ifndef MLXETH_TEST_LINUX_SHIM_H
#define MLXETH_TEST_LINUX_SHIM_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t __be16;
typedef uint32_t __be32;
typedef uint64_t __be64;

#define BIT(n) (1U << (n))
#define BIT_ULL(n) (1ULL << (n))
#define DECLARE_FLEX_ARRAY(type, name) \
    struct {                           \
        struct {                       \
        } empty_##name;                \
        type name[];                   \
    }

#endif
