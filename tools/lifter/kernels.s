# Representative hot PowerPC from the game, one kernel per label.
# Assembled for the Gekko/Broadway; the lifter sees the raw words.

        .text

# --- 1. leaf integer/compare work: the branch-heavy actor update shape ------
k_cmp:
        cmpwi   r3, 0
        beq     1f
        lwz     r4, 4(r3)
        cmpwi   r4, 16
        blt     1f
        cmpwi   r4, 64
        bgt     1f
        lwz     r5, 8(r3)
        add     r5, r5, r4
        cmpw    r5, r4
        bne     1f
        stw     r5, 12(r3)
        li      r3, 1
        blr
1:      li      r3, 0
        blr
k_cmp_end:

# --- 2. a 4x4 float matrix multiply: PSMTX-shaped leaf math -----------------
k_mtx:
        lfs     f0, 0(r3)
        lfs     f1, 4(r3)
        lfs     f2, 8(r3)
        lfs     f3, 12(r3)
        lfs     f4, 0(r4)
        lfs     f5, 16(r4)
        lfs     f6, 32(r4)
        lfs     f7, 48(r4)
        fmuls   f8, f0, f4
        fmadds  f8, f1, f5, f8
        fmadds  f8, f2, f6, f8
        fmadds  f8, f3, f7, f8
        stfs    f8, 0(r5)
        lfs     f4, 4(r4)
        lfs     f5, 20(r4)
        lfs     f6, 36(r4)
        lfs     f7, 52(r4)
        fmuls   f9, f0, f4
        fmadds  f9, f1, f5, f9
        fmadds  f9, f2, f6, f9
        fmadds  f9, f3, f7, f9
        stfs    f9, 4(r5)
        blr
k_mtx_end:

# --- 3. a memory copy loop: load/store through a guest pointer --------------
k_loop:
        mtctr   r5
2:      lwz     r6, 0(r3)
        lwz     r7, 4(r3)
        addi    r3, r3, 8
        stw     r6, 0(r4)
        stw     r7, 4(r4)
        addi    r4, r4, 8
        bdnz    2b
        blr
k_loop_end:

# --- 4. call-heavy C++ dispatch: the shape P3 says gains least --------------
k_call:
        mflr    r0
        stw     r0, 4(r1)
        stwu    r1, -16(r1)
        stw     r31, 12(r1)
        mr      r31, r3
        lwz     r3, 0(r31)
        bl      k_cmp
        lwz     r3, 4(r31)
        bl      k_cmp
        lwz     r3, 8(r31)
        bl      k_cmp
        lwz     r31, 12(r1)
        addi    r1, r1, 16
        lwz     r0, 4(r1)
        mtlr    r0
        blr
k_call_end:

# --- 5. stack-heavy leaf: the accessor choice P8 is about -------------------
k_stack:
        stwu    r1, -32(r1)
        stw     r3, 8(r1)
        stw     r4, 12(r1)
        lwz     r5, 8(r1)
        lwz     r6, 12(r1)
        add     r7, r5, r6
        stw     r7, 16(r1)
        lwz     r3, 16(r1)
        addi    r1, r1, 32
        blr
k_stack_end:

# --- 6. compares interleaved with calls: the C++ shape where a flush before
#        every call could cost more than the locals save ---------------------
k_mixed:
        mflr    r0
        stw     r0, 4(r1)
        stwu    r1, -16(r1)
        stw     r31, 12(r1)
        mr      r31, r3
        lwz     r3, 0(r31)
        cmpwi   r3, 0
        beq     3f
        bl      k_cmp
        cmpwi   r3, 1
        bne     3f
        lwz     r3, 4(r31)
        cmpwi   r3, 2
        blt     3f
        bl      k_cmp
        cmpwi   r3, 0
        beq     3f
        lwz     r3, 8(r31)
        bl      k_cmp
3:      lwz     r31, 12(r1)
        addi    r1, r1, 16
        lwz     r0, 4(r1)
        mtlr    r0
        blr
k_mixed_end:
