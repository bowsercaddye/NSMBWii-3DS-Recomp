	.text
	.globl k
k:
	fadds. f0, f4, f3
	li r7, 3
	mtctr r7
	li r9, 3
	mtctr r9
1:
	add. r30, r7, r30
	add. r9, r7, r8
	bdnz 1b
	and r8, r6, r12
	addi r3, r12, -19451
	li r5, 1
	mtctr r4
	li r9, 3
	mtctr r9
2:
	stw r3, 4(r9)
	bdnz 2b
	fcmpo cr0, f0, f7
	neg r31, r6
	fmuls. f6, f7, f4
	stfs f0, -8(r11)
	lfs f3, 8(r11)
	or r11, r8, r7
	xor. r11, r8, r9
	fcmpo cr7, f3, f5
	addi r11, r7, -19494
	bl f_callee
	cntlzw r3, r6
	and r4, r4, r6
	crnor 13, 8, 16
	xor. r9, r30, r6
	add. r9, r5, r6
	andi. r31, r4, 42125
	blr
k_end:
f_callee:
	blr
