	.text
	.globl k
k:
	crandc 13, 18, 21
	xor r12, r30, r10
	stw r6, -8(r5)
	creqv 13, 26, 3
	fcmpo cr6, f7, f1
	slwi r30, r3, 17
	fcmpu cr7, f4, f0
	mcrxr cr0
	crandc 21, 11, 6
	li r10, 3
	mtctr r7
	li r9, 3
	mtctr r9
1:
	stw r4, 4(r31)
	lwz r30, 0(r30)
	stw r31, 4(r9)
	bdnz 1b
	cntlzw r4, r6
	li r9, 3
	mtctr r8
	li r9, 3
	mtctr r9
2:
	stw r9, 4(r4)
	bdnz 2b
	mcrf cr7, cr6
	add r9, r30, r3
	fmuls. f3, f5, f1
	mcrf cr1, cr6
	crandc 10, 27, 12
	add r4, r6, r11
	ori r12, r3, 47593
	ori r30, r5, 54200
	cmpw cr1, r6, r30
	mcrxr cr7
	rlwinm. r9, r3, 27, 5, 26
	mcrf cr2, cr0
	cror 26, 19, 26
	lbz r31, -8(r4)
	mcrf cr1, cr6
	crnor 27, 19, 1
	and. r30, r6, r30
	fmr. f1, f5
	cmpw cr6, r7, r4
	rlwinm. r30, r6, 27, 6, 16
	li r8, 1
	mtctr r8
	li r9, 3
	mtctr r9
3:
	cmpw cr1, r12, r6
	cmpw cr1, r31, r30
	bdnz 3b
	rlwinm. r3, r31, 26, 14, 19
	rlwinm. r9, r3, 25, 12, 29
	srawi r9, r9, 5
	crandc 7, 31, 2
	cmplw cr2, r9, r7
	extsb. r3, r12
	blr
k_end:
f_callee:
	blr
