	.text
	.globl k
k:
	crorc 3, 4, 31
	li r31, 2
	mtctr r5
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r7)
	bdnz 1b
	li r11, 2
	mtctr r8
	li r9, 3
	mtctr r9
2:
	add. r6, r4, r11
	add. r8, r9, r4
	add. r4, r3, r9
	bdnz 2b
	sth r6, 4(r6)
	addi r6, r6, 19037
	bl f_callee
	rlwinm. r11, r10, 6, 1, 22
	cmplw cr6, r9, r30
	cmplw cr1, r11, r4
	mcrxr cr2
	cmplw cr7, r12, r8
	cmplw cr1, r4, r30
	blr
k_end:
f_callee:
	blr
