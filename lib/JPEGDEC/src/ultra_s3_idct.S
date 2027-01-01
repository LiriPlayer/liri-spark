// Inverse DCT (dequantisation, both passes, clamping) for the ESP32-S3 vector unit.
// Liri Spark Watch 25.12.2026, Apache License 2.0 like the rest of this library.
// Generated and simulated by idct_gen.py - do not edit by hand.
// void ultra_s3_idct(int16_t *pMCU, const int16_t *pQuant, const int16_t *pConst); all 16 byte aligned
// In: 64 coefficients, quantisers scaled as in JPEGFixQuantD(). Out: 64 pixels in the first 64 bytes of pMCU.
#if defined (ARDUINO_ARCH_ESP32) && !defined(NO_SIMD)
#if __has_include ("dsps_fft2r_platform.h")
#include "dsps_fft2r_platform.h"
#if (dsps_fft2r_sc16_aes3_enabled == 1)
    .section .rodata
    .align 16
    .global ultra_s3_idct_const
ultra_s3_idct_const:
    .short 362, 473, 277, -669, -32640
    .text
    .align 4
    .global ultra_s3_idct
    .type   ultra_s3_idct,@function
ultra_s3_idct:
    entry    a1, 96
    mov      a5, a1
    ssai     0
    ee.vld.128.ip   q0, a2, 64
    ee.vld.128.ip   q4, a3, 64
    ee.vmul.s16     q0, q0, q4
    ee.vld.128.ip   q1, a2, -32
    ee.vld.128.ip   q5, a3, -32
    ee.vmul.s16     q1, q1, q5
    ee.vld.128.ip   q2, a2, 64
    ee.vld.128.ip   q6, a3, 64
    ee.vmul.s16     q2, q2, q6
    ee.vld.128.ip   q3, a2, -80
    ee.vld.128.ip   q7, a3, -80
    ee.vmul.s16     q3, q3, q7
    ssai     8
    ee.vadds.s16    q4, q0, q1
    ee.vsubs.s16    q5, q0, q1
    ee.vadds.s16    q6, q2, q3
    ee.vsubs.s16    q7, q2, q3
    ee.vldbc.16.ip  q0, a4, 0
    ee.vmul.s16     q7, q7, q0
    ee.vsubs.s16    q7, q7, q6
    ee.vadds.s16    q0, q4, q6
    ee.vsubs.s16    q1, q4, q6
    ee.vadds.s16    q2, q5, q7
    ee.vsubs.s16    q3, q5, q7
    ee.vst.128.ip   q0, a5, 16
    ee.vst.128.ip   q2, a5, 16
    ee.vst.128.ip   q3, a5, 16
    ee.vst.128.ip   q1, a5, -48
    ssai     0
    ee.vld.128.ip   q0, a2, 32
    ee.vld.128.ip   q4, a3, 32
    ee.vmul.s16     q0, q0, q4
    ee.vld.128.ip   q1, a2, 32
    ee.vld.128.ip   q5, a3, 32
    ee.vmul.s16     q1, q1, q5
    ee.vld.128.ip   q2, a2, 32
    ee.vld.128.ip   q6, a3, 32
    ee.vmul.s16     q2, q2, q6
    ee.vld.128.ip   q3, a2, -112
    ee.vld.128.ip   q7, a3, -112
    ee.vmul.s16     q3, q3, q7
    ssai     8
    ee.vadds.s16    q4, q2, q1
    ee.vsubs.s16    q5, q2, q1
    ee.vadds.s16    q6, q0, q3
    ee.vsubs.s16    q7, q0, q3
    ee.vadds.s16    q0, q6, q4
    ee.vsubs.s16    q1, q6, q4
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q1, q1, q3
    ee.vadds.s16    q2, q5, q7
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q2, q2, q3
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q7, q7, q3
    ee.vsubs.s16    q7, q7, q2
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q5, q5, q3
    ee.vadds.s16    q5, q5, q2
    ee.vsubs.s16    q5, q5, q0
    ee.vsubs.s16    q1, q1, q5
    ee.vadds.s16    q7, q7, q1
    ee.vld.128.ip   q3, a5, 16
    ee.vadds.s16    q2, q3, q0
    ee.vsubs.s16    q3, q3, q0
    ee.vld.128.ip   q0, a5, 16
    ee.vadds.s16    q6, q0, q5
    ee.vsubs.s16    q5, q0, q5
    ee.vld.128.ip   q0, a5, 16
    ee.vadds.s16    q4, q0, q1
    ee.vsubs.s16    q1, q0, q1
    ee.vld.128.ip   q0, a5, -48
    ee.vadds.s16    q0, q0, q7
    ee.vadds.s16    q7, q7, q7
    ee.vsubs.s16    q7, q0, q7
    ee.vzip.16      q2, q0
    ee.vzip.16      q6, q1
    ee.vzip.16      q4, q5
    ee.vzip.16      q7, q3
    ee.vzip.16      q2, q4
    ee.vzip.16      q0, q5
    ee.vzip.16      q6, q7
    ee.vzip.16      q1, q3
    ee.vzip.16      q2, q6
    ee.vzip.16      q4, q7
    ee.vzip.16      q0, q1
    ee.vzip.16      q5, q3
    ee.vst.128.ip   q6, a2, 16
    ee.vst.128.ip   q7, a2, 16
    ee.vst.128.ip   q1, a2, 16
    ee.vst.128.ip   q3, a2, -48
    ee.vadds.s16    q1, q2, q0
    ee.vsubs.s16    q3, q2, q0
    ee.vadds.s16    q6, q4, q5
    ee.vsubs.s16    q7, q4, q5
    addi     a4, a4, -6
    ee.vldbc.16.ip  q2, a4, 0
    ee.vmul.s16     q7, q7, q2
    ee.vsubs.s16    q7, q7, q6
    ee.vadds.s16    q2, q1, q6
    ee.vsubs.s16    q0, q1, q6
    ee.vadds.s16    q4, q3, q7
    ee.vsubs.s16    q5, q3, q7
    ee.vst.128.ip   q2, a5, 16
    ee.vst.128.ip   q4, a5, 16
    ee.vst.128.ip   q5, a5, 16
    ee.vst.128.ip   q0, a5, -48
    ee.vld.128.ip   q0, a2, 16
    ee.vld.128.ip   q1, a2, 16
    ee.vld.128.ip   q2, a2, 16
    ee.vld.128.ip   q3, a2, -48
    ee.vadds.s16    q4, q2, q1
    ee.vsubs.s16    q5, q2, q1
    ee.vadds.s16    q6, q0, q3
    ee.vsubs.s16    q7, q0, q3
    ee.vadds.s16    q0, q6, q4
    ee.vsubs.s16    q1, q6, q4
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q1, q1, q3
    ee.vadds.s16    q2, q5, q7
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q2, q2, q3
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q7, q7, q3
    ee.vsubs.s16    q7, q7, q2
    addi     a4, a4, 2
    ee.vldbc.16.ip  q3, a4, 0
    ee.vmul.s16     q5, q5, q3
    ee.vadds.s16    q5, q5, q2
    ee.vsubs.s16    q5, q5, q0
    ee.vsubs.s16    q1, q1, q5
    ee.vadds.s16    q7, q7, q1
    ee.vld.128.ip   q3, a5, 16
    ee.vadds.s16    q2, q3, q0
    ee.vsubs.s16    q3, q3, q0
    ee.vld.128.ip   q0, a5, 16
    ee.vadds.s16    q6, q0, q5
    ee.vsubs.s16    q5, q0, q5
    ee.vld.128.ip   q0, a5, 16
    ee.vadds.s16    q4, q0, q1
    ee.vsubs.s16    q1, q0, q1
    ee.vld.128.ip   q0, a5, -48
    ee.vadds.s16    q0, q0, q7
    ee.vadds.s16    q7, q7, q7
    ee.vsubs.s16    q7, q0, q7
    ee.vzip.16      q2, q0
    ee.vzip.16      q6, q1
    ee.vzip.16      q4, q5
    ee.vzip.16      q7, q3
    ee.vzip.16      q2, q4
    ee.vzip.16      q0, q5
    ee.vzip.16      q6, q7
    ee.vzip.16      q1, q3
    ee.vzip.16      q2, q6
    ee.vzip.16      q4, q7
    ee.vzip.16      q0, q1
    ee.vzip.16      q5, q3
    ee.vadds.s16    q2, q2, q2
    ee.vadds.s16    q6, q6, q6
    ee.vadds.s16    q4, q4, q4
    ee.vadds.s16    q7, q7, q7
    ee.vadds.s16    q0, q0, q0
    ee.vadds.s16    q1, q1, q1
    ee.vadds.s16    q5, q5, q5
    ee.vadds.s16    q3, q3, q3
    ee.vadds.s16    q2, q2, q2
    ee.vadds.s16    q6, q6, q6
    ee.vadds.s16    q4, q4, q4
    ee.vadds.s16    q7, q7, q7
    ee.vadds.s16    q0, q0, q0
    ee.vadds.s16    q1, q1, q1
    ee.vadds.s16    q5, q5, q5
    ee.vadds.s16    q3, q3, q3
    ee.vadds.s16    q2, q2, q2
    ee.vadds.s16    q6, q6, q6
    ee.vadds.s16    q4, q4, q4
    ee.vadds.s16    q7, q7, q7
    ee.vadds.s16    q0, q0, q0
    ee.vadds.s16    q1, q1, q1
    ee.vadds.s16    q5, q5, q5
    ee.vadds.s16    q3, q3, q3
    ee.vunzip.8     q2, q6
    addi     a4, a4, 2
    ee.vldbc.16.ip  q2, a4, 0
    ee.xorq         q6, q6, q2
    ee.vst.128.ip   q6, a2, 16
    ee.vunzip.8     q4, q7
    ee.xorq         q7, q7, q2
    ee.vst.128.ip   q7, a2, 16
    ee.vunzip.8     q0, q1
    ee.xorq         q1, q1, q2
    ee.vst.128.ip   q1, a2, 16
    ee.vunzip.8     q5, q3
    ee.xorq         q3, q3, q2
    ee.vst.128.ip   q3, a2, 16
    retw.n
#endif
#endif
#endif
