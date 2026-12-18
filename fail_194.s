	.text
	.globl k
k:
	addi r3, r10, 4591
	lha r7, -8(r4)
	li r4, 3
	mtctr r3
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r3, r12
	stw r6, 4(r9)
	cmpw cr6, r3, r6
	bdnz 1b
	add. r10, r9, r10
	li r30, 1
	mtctr r31
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r12, r12
	lwz r9, 0(r6)
	bdnz 2b
	mcrxr cr6
	li r3, 2
	mtctr r8
	li r9, 3
	mtctr r9
3:
	lwz r31, 0(r7)
	stw r10, 4(r10)
	bdnz 3b
	srawi r12, r7, 11
	fneg. f1, f2
	ori r10, r9, 12954
	lhz r10, -16(r3)
	add. r31, r9, r8
	mcrxr cr7
	ori r12, r31, 22103
	stw r31, 0(r7)
	rlwinm r5, r11, 23, 14, 24
	fneg. f2, f7
	mcrf cr2, cr1
	lhz r6, -8(r12)
	blr
k_end:
f_callee:
	blr
