	.text
	.globl k
k:
	bne cr6, 1f
	mcrf cr0, cr0
	cmpwi cr6, r7, 3488
	cntlzw r9, r30
	mcrf cr0, cr0
	li r5, 2
	mtctr r11
	li r9, 3
	mtctr r9
2:
	lwz r31, 0(r5)
	add. r9, r31, r5
	bdnz 2b
	lfs f5, 8(r4)
	lwz r7, -12(r12)
	fcmpo cr0, f3, f1
	cmplw cr0, r7, r8
	andi. r5, r31, 25022
	li r9, 3
	mtctr r30
	li r9, 3
	mtctr r9
3:
	add. r12, r12, r7
	cmpw cr2, r5, r3
	add. r9, r12, r5
	bdnz 3b
	srawi r3, r10, 3
1:
	ori r31, r3, 30281
	add. r7, r8, r4
	andi. r11, r6, 60640
	stfs f6, 8(r4)
	ori r8, r10, 8242
	bge cr6, 4f
	add r4, r11, r10
	xor r10, r7, r6
4:
	mfcr r9
	bl f_callee
	cror 24, 5, 31
	addi r30, r9, 26563
	cmplw cr1, r30, r9
	bl f_callee
	mcrf cr0, cr2
	blr
k_end:
f_callee:
	blr
