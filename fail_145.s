	.text
	.globl k
k:
	rlwinm r9, r8, 14, 25, 26
	andi. r31, r7, 10253
	cntlzw r3, r31
	lfs f5, 4(r9)
	li r10, 2
	mtctr r11
	li r9, 3
	mtctr r9
1:
	lwz r8, 0(r6)
	lwz r11, 0(r11)
	bdnz 1b
	subf r9, r6, r8
	stb r9, 16(r31)
	mcrf cr2, cr7
	bl f_callee
	blr
k_end:
f_callee:
	blr
