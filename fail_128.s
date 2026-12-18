	.text
	.globl k
k:
	fmuls. f0, f5, f3
	mcrf cr1, cr7
	subf. r5, r9, r12
	subf. r8, r9, r11
	mfcr r9
	lfs f2, -4(r8)
	lfs f2, 8(r8)
	cmpw cr1, r31, r30
	xori r7, r3, 55331
	mcrf cr6, cr7
	bne cr0, 1f
	cmplw cr1, r11, r10
	bl f_callee
	crnor 11, 29, 29
	bl f_callee
	subf r5, r3, r31
	lfs f5, 4(r8)
	addi r30, r30, -12275
1:
	li r3, 3
	mtctr r11
	li r9, 3
	mtctr r9
2:
	lwz r4, 0(r9)
	lwz r9, 0(r11)
	stw r4, 4(r7)
	bdnz 2b
	mcrf cr2, cr6
	crand 26, 0, 20
	or r7, r30, r7
	fabs. f2, f0
	add. r11, r7, r3
	bne cr7, 3f
	rlwinm r11, r12, 23, 3, 28
3:
	lfs f1, 4(r5)
	srawi r10, r10, 27
	blr
k_end:
f_callee:
	blr
