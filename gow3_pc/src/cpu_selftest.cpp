// cpu_selftest.cpp - gow3-probe --cpu-check: the CPU check a game start makes (probe.cpp), on its own, plus each of the
// PS4's instruction sets that the CPU reports run once with a known answer. CI runs it on the Intel Mac runner and on
// Apple silicon under Rosetta 2, where the "CPU" is Rosetta's translation: a set it reports must also compute right.
// The ones the CPU lacks and the runtime emulates (runtime_isa.cpp) are named; their emulation is tested by isa-test.
extern "C" {
#include "cpu_check.h"   // (a C file's header: its functions keep C names)
}

#include <immintrin.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" int runtime_isa_configure(uint32_t leaf1_ecx, uint32_t leaf7_ebx, uint32_t ext1_ecx, char *missing,
                                     size_t size);

namespace {

// Each check is compiled for its own instruction set and runs only when the CPU reports that set. The inputs are
// volatile, so the compiler cannot work the answers out itself.
__attribute__((target("sse4.2"))) bool sse42_right() {   // CRC-32C of "123456789" is 0xE3069283 (its check value)
    static const volatile unsigned char text[] = "123456789";
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned i = 0; i < 9; ++i) crc = _mm_crc32_u8(crc, text[i]);
    return (crc ^ 0xFFFFFFFFu) == 0xE3069283u;
}
__attribute__((target("popcnt"))) bool popcnt_right() {
    volatile uint32_t v = 0xF0F0u;
    return _mm_popcnt_u32(v) == 8;
}
__attribute__((target("movbe"))) bool movbe_right() {   // (no intrinsic: one instruction of assembly)
    uint32_t v = 0, x = 0x11223344u;
    __asm__ volatile("movbel %1, %0" : "=r"(v) : "m"(x));
    return v == 0x44332211u;
}
__attribute__((target("avx"))) bool avx_right() {
    volatile float half = 1.5f;
    const __m256 sum = _mm256_add_ps(_mm256_set1_ps(half), _mm256_set_ps(8, 7, 6, 5, 4, 3, 2, 1));
    float out[8];
    _mm256_storeu_ps(out, sum);
    for (int i = 0; i < 8; ++i)
        if (out[i] != (float)(i + 1) + 1.5f) return false;
    return true;
}
__attribute__((target("f16c"))) bool f16c_right() {   // half floats 1.0 and -2.0
    volatile unsigned short one = 0x3C00, minus_two = 0xC000;
    return _cvtsh_ss(one) == 1.0f && _cvtsh_ss(minus_two) == -2.0f;
}
__attribute__((target("bmi"))) bool bmi1_right() {
    volatile uint32_t low = 0x0Fu, all = 0xFFu, eight = 8u, word = 0xABCDu;
    return _andn_u32(low, all) == 0xF0u && _tzcnt_u32(eight) == 3u && _bextr_u32(word, 4, 8) == 0xBCu;
}
__attribute__((target("lzcnt"))) bool lzcnt_right() {
    volatile uint32_t one = 1u, zero = 0u;
    return _lzcnt_u32(one) == 31u && _lzcnt_u32(zero) == 32u;
}

struct Set {
    const char *name;
    uint32_t CpuFeatureWords::*word;
    uint32_t bit;
    bool (*right)();
};
const Set sets[] = {   // the bits cpu_check.c checks
    {"SSE4.2", &CpuFeatureWords::leaf1_ecx, 1u << 20, sse42_right}, {"POPCNT", &CpuFeatureWords::leaf1_ecx, 1u << 23, popcnt_right},
    {"MOVBE", &CpuFeatureWords::leaf1_ecx, 1u << 22, movbe_right},  {"AVX", &CpuFeatureWords::leaf1_ecx, 1u << 28, avx_right},
    {"F16C", &CpuFeatureWords::leaf1_ecx, 1u << 29, f16c_right},    {"BMI1", &CpuFeatureWords::leaf7_ebx, 1u << 3, bmi1_right},
    {"LZCNT", &CpuFeatureWords::ext1_ecx, 1u << 5, lzcnt_right},
};

}  // namespace

// 0: a game would start and every reported set computed right; 20: a game start would stop (as probe.cpp's check);
// 1: a reported set gave a wrong answer
extern "C" int cpu_check_only(void) {
    const CpuFeatureWords words = cpu_feature_words();
    if (const char *rosetta = std::getenv("ROSETTA_ADVERTISE_AVX"))   // (macOS: host_macos_rosetta_avx sets it)
        std::printf("CPU: ROSETTA_ADVERTISE_AVX=%s\n", rosetta);
    int wrong = 0;
    for (const Set &s : sets) {
        if (!(words.*s.word & s.bit)) {
            std::printf("CPU: %-6s not reported\n", s.name);
            continue;
        }
        std::printf("CPU: %-6s reported, ", s.name);
        std::fflush(stdout);   // (should the instruction itself fail, the log shows which)
        const bool right = s.right();
        std::printf("%s\n", right ? "right answer" : "WRONG answer");
        wrong += right ? 0 : 1;
    }
    // what a game start does with the result (probe.cpp): the sets the runtime emulates count as present
    char emulated[64], missing[128];
    const int emulation = runtime_isa_configure(words.leaf1_ecx, words.leaf7_ebx, words.ext1_ecx, emulated, sizeof emulated);
    CpuFeatureWords checked = words;
    if (emulation) {
        checked.leaf1_ecx |= (1u << 22) | (1u << 29);   // MOVBE, F16C
        checked.leaf7_ebx |= 1u << 3;                   // BMI1
        checked.ext1_ecx |= 1u << 5;                    // LZCNT
    }
    if (emulation == 1) std::printf("CPU: %s emulated at run time\n", emulated);
    if (cpu_missing_features(checked, missing, sizeof missing)) {
        std::printf("CPU check: STOP, a game start would stop here: it needs %s\n", missing);
        return 20;
    }
    if (wrong) {
        std::printf("CPU check: FAIL, %d instruction set(s) gave a wrong answer\n", wrong);
        return 1;
    }
    std::printf("CPU check: PASS\n");
    return 0;
}
