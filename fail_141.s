	.text
	.globl k
k:
	lfs f7, -8(r6)
	cmplw cr6, r31, r6
	andi. r8, r6, 15470
	li r10, 3
	mtctr r9
	li r9, 3
	mtctr r9
1:
	add. r9, r9, r8
	stw r8, 4(r4)
	lwz r10, 0(r31)
	bdnz 1b
	li r9, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	add. r10, r10, r11
	add. r4, r12, r9
	cmpw cr6, r5, r8
	bdnz 2b
	mtcrf 59, r5
	srwi r5, r4, 30
	fneg. f1, f1
	cmpwi cr7, r3, 17348
	cmplwi cr7, r8, 30885
	mfcr r6
	cmpwi cr1, r30, 30437
	li r30, 3
	mtctr r8
	li r9, 3
	mtctr r9
3:
	cmpw cr2, r31, r8
	bdnz 3b
	addi r31, r7, 1125
	addi r31, r12, -21275
	addi r4, r10, 7081
	add r4, r6, r12
	blt cr0, 4f
4:
	stfs f7, 0(r10)
	cmplwi cr6, r3, 1703
	blr
k_end:
f_callee:
	blr
