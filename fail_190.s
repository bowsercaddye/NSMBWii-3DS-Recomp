	.text
	.globl k
k:
	stb r31, 16(r6)
	stb r3, -12(r7)
	rlwinm r9, r5, 27, 14, 31
	lbz r31, -12(r31)
	li r8, 3
	mtctr r30
	li r9, 3
	mtctr r9
1:
	add. r8, r30, r31
	bdnz 1b
	xor. r7, r5, r5
	rlwinm. r8, r4, 8, 0, 27
	stfs f4, 4(r6)
	stw r8, -8(r31)
	mtcrf 207, r4
	lfs f6, 0(r31)
	li r11, 2
	mtctr r30
	li r9, 3
	mtctr r9
2:
	stw r9, 4(r3)
	stw r3, 4(r3)
	cmpw cr1, r12, r8
	bdnz 2b
	stw r6, 4(r10)
	bne cr2, 3f
	stb r31, 8(r5)
	addi r12, r8, -2464
3:
	li r7, 1
	mtctr r5
	li r9, 3
	mtctr r9
4:
	stw r9, 4(r3)
	bdnz 4b
	fcmpu cr0, f2, f7
	bl f_callee
	andi. r11, r4, 16628
	sth r8, -8(r12)
	blr
k_end:
f_callee:
	blr
