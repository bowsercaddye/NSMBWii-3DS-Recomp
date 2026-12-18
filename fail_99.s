	.text
	.globl k
k:
	cmplwi cr0, r5, 14248
	add. r31, r11, r4
	mfcr r6
	add r10, r9, r9
	cmplw cr6, r9, r10
	srawi r9, r3, 1
	xori r6, r4, 58250
	addi r8, r30, 32316
	extsh r4, r12
	li r9, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r8, r3
	cmpw cr7, r10, r12
	add. r31, r12, r8
	bdnz 1b
	fmuls. f0, f3, f2
	li r31, 2
	mtctr r30
	li r9, 3
	mtctr r9
2:
	cmpw cr1, r4, r31
	bdnz 2b
	add. r4, r30, r4
	mfcr r5
	lfs f0, 0(r30)
	li r8, 3
	mtctr r4
	li r9, 3
	mtctr r9
3:
	lwz r30, 0(r30)
	cmpw cr7, r10, r10
	stw r10, 4(r4)
	bdnz 3b
	cmpw cr7, r8, r30
	lbz r4, 12(r12)
	cmplwi cr7, r3, 13465
	addi r8, r4, -16058
	srawi r5, r30, 14
	stw r7, 0(r31)
	fadds. f3, f5, f4
	crxor 1, 20, 12
	xori r5, r10, 16619
	li r3, 3
	mtctr r6
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r8, r10
	add. r6, r7, r31
	stw r3, 4(r31)
	bdnz 4b
	mcrxr cr2
	extsh. r5, r12
	srawi r31, r4, 6
	crand 15, 25, 5
	srawi r5, r9, 19
	mcrf cr2, cr2
	lfs f1, -8(r6)
	lfs f6, 4(r9)
	blr
k_end:
f_callee:
	blr
