	.text
	.globl k
k:
	fmuls. f6, f5, f7
	sth r9, -16(r30)
	rlwinm. r9, r5, 20, 10, 28
	srwi r11, r30, 28
	add r6, r7, r12
	cmplw cr1, r3, r6
	li r4, 3
	mtctr r7
	li r9, 3
	mtctr r9
1:
	add. r4, r12, r9
	bdnz 1b
	addi r30, r6, 30064
	mcrxr cr1
	lha r31, -8(r3)
	add r7, r5, r7
	cntlzw. r7, r31
	crand 4, 7, 28
	add r4, r4, r7
	xori r10, r10, 47759
	li r12, 3
	mtctr r9
	li r9, 3
	mtctr r9
2:
	lwz r31, 0(r30)
	bdnz 2b
	ori r4, r30, 33869
	ori r10, r30, 10396
	extsb. r8, r10
	subf r5, r6, r7
	bl f_callee
	stfs f0, 8(r11)
	bl f_callee
	mcrf cr2, cr7
	mcrf cr0, cr2
	mcrf cr2, cr2
	cmplwi cr2, r6, 8770
	mcrxr cr2
	cmpw cr2, r8, r12
	lhz r6, -12(r5)
	andi. r12, r7, 12490
	subf r9, r7, r7
	subf r4, r6, r6
	extsh r11, r5
	extsh. r6, r8
	blr
k_end:
f_callee:
	blr
