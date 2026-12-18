	.text
	.globl k
k:
	li r31, 1
	mtctr r10
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r4)
	bdnz 1b
	fcmpo cr0, f6, f4
	li r4, 2
	mtctr r30
	li r9, 3
	mtctr r9
2:
	cmpw cr7, r12, r10
	cmpw cr7, r3, r11
	stw r4, 4(r4)
	bdnz 2b
	addi r10, r31, 30823
	subf. r6, r3, r30
	sth r11, 16(r10)
	bl f_callee
	mcrxr cr2
	fmr. f6, f3
	cmpw cr2, r4, r3
	rlwinm. r8, r9, 23, 8, 10
	bl f_callee
	blr
k_end:
f_callee:
	blr
