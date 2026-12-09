#include "fp.h"
#include <cpuid.h>
#include <immintrin.h>
#include <stdio.h>

void trap(Trap reason) {
    fprintf(stderr, "Unexpected trap (%s)\n", trapDescription(reason));
    abort();
}

static __attribute__((noinline)) int runTest(void) {
    m2_fpInstance instance;
    /*
     * The exact result is -epsilon^2.
     * Rounding the product first gives +0.
     */
    volatile F32 f32Left = 1.0f + 0x1p-23f;
    const F32 f32Right = 1.0f - 0x1p-23f;
    const F64 f64Left = 1.0 + 0x1p-52;
    const F64 f64Right = 1.0 - 0x1p-52;
    const U32 fusedF32 = 0xa8800000u;
    const U64 fusedF64 = 0xb970000000000000ull;
    const U32 expectedF32 = W2C2_ALLOW_FP_CONTRACTION ? fusedF32 : 0;
    const U64 expectedF64 = W2C2_ALLOW_FP_CONTRACTION ? fusedF64 : 0;
    F32 hostProduct;
    U32 hostBits;
    U32 f32Bits;
    U64 f64Bits;

    hostProduct = f32Left * f32Right;
    hostBits = i32_reinterpret_f32(hostProduct - 1.0f);
    m2_fpInstantiate(&instance, NULL);
    f32Bits = m2_fpExport3_f32(&instance, f32Left, f32Right, -1.0f);
    f64Bits = m2_fpExport3_f64(&instance, f64Left, f64Right, -1.0);
    m2_fpFreeInstance(&instance);

    if (f32Bits != expectedF32
        || f64Bits != expectedF64
        || hostBits != fusedF32) {
        fprintf(
            stderr,
            "FAIL FP contraction (allow=%d)\n"
            "  Expected f32=%08x, f64=%016llx, host f32=%08x\n"
            "  Got      f32=%08x, f64=%016llx, host f32=%08x\n",
            W2C2_ALLOW_FP_CONTRACTION,
            expectedF32, expectedF64, fusedF32,
            f32Bits, f64Bits, hostBits
        );
        return 1;
    }
    printf("PASS FP contraction (allow=%d)\n", W2C2_ALLOW_FP_CONTRACTION);
    return 0;
}

__attribute__((target("no-avx,no-fma,xsave"))) int main(void) {
    unsigned eax, ebx, ecx, edx;
    const unsigned required = bit_FMA | bit_AVX | bit_OSXSAVE;

    /* Check FMA support and XMM/YMM state before executing AVX code. */
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)
        || (ecx & required) != required
        || (_xgetbv(0) & 6) != 6) {
        puts("SKIP FP contraction requires FMA and OS support for AVX");
        return 0;
    }
    return runTest();
}
