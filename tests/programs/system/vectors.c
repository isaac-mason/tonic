#include <stdint.h>
#if defined(__x86_64__)
#include <immintrin.h>
#else
#include <arm_neon.h>
#endif

#if defined(__x86_64__)
__attribute__((target("ssse3"))) static uint32_t matches(const uint8_t *data) {
    __m128i order = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m128i bytes = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)data), order);
    return (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(bytes, _mm_set1_epi8('a')));
}
#else
static uint32_t matches(const uint8_t *data) {
    static const uint8_t bits[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    static const uint8_t order[16] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
    uint8x16_t bytes = vqtbl1q_u8(vld1q_u8(data), vld1q_u8(order));
    uint8x16_t masked = vandq_u8(vceqq_u8(bytes, vdupq_n_u8('a')), vld1q_u8(bits));
    return vaddv_u8(vget_low_u8(masked)) | (uint32_t)vaddv_u8(vget_high_u8(masked)) << 8;
}
#endif

int main(void) {
    uint8_t data[16] = {0};
    data[0] = data[15] = 'a';
    if (matches(data) != 0x8001) return 1;
    data[0] = 0;
    data[1] = 'a';
    return matches(data) != 0x4001 ? 2 : 0;
}
