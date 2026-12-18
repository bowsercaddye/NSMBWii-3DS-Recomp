	.text
	.globl k
k:
	addi r12, r3, 26031
	mcrxr cr2
	li r11, 1
	mtctr r9
	li r9, 3
	mtctr r9
1:
	lwz r30, 0(r31)
	add. r30, r3, r7
	bdnz 1b
	add. r12, r8, r8
	creqv 31, 16, 25
	cntlzw. r5, r12
	cmplwi cr2, r7, 30156
	add r10, r8, r8
	cror 24, 2, 17
	lhz r8, -12(r10)
	rlwinm. r7, r5, 12, 10, 28
	cmpwi cr7, r12, 30244
	li r9, 2
	mtctr r31
	li r9, 3
	mtctr r9
2:
	stw r7, 4(r12)
	bdnz 2b
	fadds. f7, f6, f4
	stw r6, -8(r10)
	mcrxr cr1
	addi r12, r7, 206
	add r6, r30, r9
	cmpw cr6, r30, r4
	lhz r7, 12(r9)
	srawi r6, r9, 19
	srwi r12, r11, 14
	blr
k_end:
f_callee:
	blr
