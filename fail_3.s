	.text
	.globl k
k:
	stb r8, 4(r31)
	subf. r9, r4, r3
	li r7, 1
	mtctr r8
	li r9, 3
	mtctr r9
1:
	stw r7, 4(r30)
	lwz r6, 0(r7)
	bdnz 1b
	extsb. r12, r7
	mcrf cr0, cr1
	lhz r9, -12(r3)
	crnor 21, 14, 28
	stb r11, -16(r8)
	crxor 10, 21, 16
	fadds. f5, f1, f6
	bl f_callee
	extsb r12, r31
	bl f_callee
	blr
k_end:
f_callee:
	blr
