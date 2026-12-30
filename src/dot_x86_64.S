/* Linux x86-64, SysV DotQ8(w=rdi, xd=rsi, xq=rdx, nb=ecx).
 * No stack, calls or callee-saved registers. No FP contraction. */
#if !defined(__linux__) || !defined(__ELF__) || !defined(__x86_64__) || defined(__ILP32__)
#error "ASM_DOT requires Linux ELF x86-64 (LP64)"
#endif
.intel_syntax noprefix
.section .rodata
.p2align 5
.Lshift: .long 0,0,0,0,4,4,4,4
.Lspread: .quad 0,0x0101010101010101,0x0202020202020202,0x0303030303030303
.Lbit: .quad 0x8040201008040201,0x8040201008040201,0x8040201008040201,0x8040201008040201
.Lones: .short 1
.Llow: .byte 15
.Lhigh: .byte 240

.text
.macro start name
    .p2align 5
    .globl \name
    .hidden \name
    .type \name,@function
\name:
    vxorps xmm0, xmm0, xmm0
    vpbroadcastw ymm7, WORD PTR [rip+.Lones]
.endm

/* ymm1 = weights, ymm2 = scale product. Magnitude 128 stays unsigned.
 * Each signed pair has magnitude <= 2*128*127 = 32512. */
.macro accumulate offset
    vmovdqu ymm3, [rdx+\offset]
    vpabsb ymm4, ymm1
    vpsignb ymm3, ymm3, ymm1
    vpmaddubsw ymm4, ymm4, ymm3
    vpmaddwd ymm4, ymm4, ymm7
    vcvtdq2ps ymm4, ymm4
    vmulps ymm4, ymm2, ymm4
    vaddps ymm0, ymm0, ymm4
.endm

.macro finish name
    vextractf128 xmm1, ymm0, 1
    vaddps xmm0, xmm0, xmm1
    /* Swap pairs so unused lanes repeat valid sums instead of doubling
     * lanes 2/3 and potentially raising spurious FP exceptions. */
    vshufps xmm1, xmm0, xmm0, 0x4e
    vaddps xmm0, xmm0, xmm1
    vshufps xmm1, xmm0, xmm0, 1
    vaddss xmm0, xmm0, xmm1
    vzeroupper
    ret
    .size \name, .-\name
.endm

start dot_q8_asm
    test ecx, ecx
    jz .Lout8
.Lloop8:
    vbroadcastss ymm2, [rdi]
    vbroadcastss ymm5, [rsi]
    vmulps ymm2, ymm2, ymm5
    vmovdqu ymm1, [rdi+4]
    accumulate 0
    add rdi, 36
    add rsi, 4
    add rdx, 32
    dec ecx
    jnz .Lloop8
.Lout8:
    finish dot_q8_asm

/* Exactly 2 + 4 + 16 bytes. A clear fifth bit means the top
 * nibble of the signed result is 0xf, otherwise it is zero. */
.macro q5block i
    vpbroadcastw xmm2, WORD PTR [rdi+22*\i]
    vpbroadcastd ymm5, DWORD PTR [rdi+22*\i+2]
    vbroadcasti128 ymm1, [rdi+22*\i+6]
    vbroadcastss ymm6, [rsi+4*\i]
    vcvtph2ps ymm2, xmm2
    vpshufb ymm5, ymm5, ymm8
    vpsrlvd ymm1, ymm1, ymm9
    vpand ymm5, ymm5, ymm10
    vmulps ymm2, ymm2, ymm6
    vpcmpeqb ymm5, ymm5, ymm11
    vpand ymm1, ymm1, ymm12
    vpand ymm5, ymm5, ymm13
    vpor ymm1, ymm1, ymm5
    accumulate 32*\i
.endm

.macro q5 name, width
    start \name
    vmovdqa ymm8, [rip+.Lspread]
    vmovdqa ymm9, [rip+.Lshift]
    vmovdqa ymm10, [rip+.Lbit]
    vpxor xmm11, xmm11, xmm11
    vpbroadcastb ymm12, BYTE PTR [rip+.Llow]
    vpbroadcastb ymm13, BYTE PTR [rip+.Lhigh]
    test ecx, ecx
    jz 3f
.if \width == 2
    test ecx, 1
    jz 1f
    q5block 0
    add rdi, 22
    add rsi, 4
    add rdx, 32
    dec ecx
    jz 3f
.endif
1:
    q5block 0
.if \width == 2
    q5block 1
.endif
    add rdi, 22*\width
    add rsi, 4*\width
    add rdx, 32*\width
    sub ecx, \width
    jnz 1b
3:
    finish \name
.endm
q5 dot_q5_asm, 1
q5 dot_q5_asm2, 2
.section .note.GNU-stack,"",@progbits
