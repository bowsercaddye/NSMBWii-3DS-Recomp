	.text
	.globl k
k:
	neg. r31, r10
	li r30, 2
	mtctr r31
	li r9, 3
	mtctr r9
1:
	add. r5, r8, r8
	bdnz 1b
	stw r31, 0(r11)
	xor r7, r12, r11
	mcrxr cr6
	stw r4, 8(r12)
	cmpw cr1, r30, r10
	li r12, 2
	mtctr r12
	li r9, 3
	mtctr r9
2:
	stw r10, 4(r9)
	bdnz 2b
	cmplw cr6, r6, r6
	lha r7, 8(r11)
	li r9, 3
	mtctr r4
	li r9, 3
	mtctr r9
3:
	cmpw cr0, r6, r6
	stw r7, 4(r6)
	stw r8, 4(r12)
	bdnz 3b
	mcrxr cr1
	bge cr2, 4f
	rlwinm. r30, r12, 10, 10, 12
4:
	add r30, r3, r30
	bl f_callee
	blr
k_end:
f_callee:
	blr
