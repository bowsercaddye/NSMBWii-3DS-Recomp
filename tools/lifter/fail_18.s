	.text
	.globl k
k:
	mcrf cr2, cr1
	subf r12, r12, r30
	lbz r6, -8(r5)
	cmpw cr0, r9, r31
	addi r3, r10, 25045
	li r7, 3
	mtctr r30
	li r9, 3
	mtctr r9
1:
	lwz r30, 0(r6)
	cmpw cr2, r5, r5
	bdnz 1b
	cmplw cr2, r11, r8
	li r3, 2
	mtctr r4
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r7, r31
	bdnz 2b
	neg. r31, r6
	mcrf cr0, cr1
	subf r3, r6, r6
	fcmpu cr7, f2, f4
	li r31, 3
	mtctr r3
	li r9, 3
	mtctr r9
3:
	lwz r30, 0(r30)
	add. r31, r31, r4
	add. r8, r5, r5
	bdnz 3b
	subf r9, r11, r3
	li r12, 3
	mtctr r9
	li r9, 3
	mtctr r9
4:
	add. r10, r3, r12
	add. r30, r8, r31
	cmpw cr2, r6, r7
	bdnz 4b
	subf. r31, r9, r8
	rlwinm. r6, r10, 30, 4, 28
	bl f_callee
	mcrf cr7, cr0
	cmpw cr6, r12, r9
	or. r31, r7, r30
	and. r31, r4, r12
	fcmpo cr2, f6, f2
	li r5, 3
	mtctr r3
	li r9, 3
	mtctr r9
5:
	stw r12, 4(r7)
	cmpw cr1, r8, r3
	cmpw cr7, r6, r6
	bdnz 5b
	slwi r3, r7, 8
	add. r5, r8, r30
	cmplwi cr7, r9, 26632
	extsb. r30, r5
	stw r30, 4(r3)
	bl f_callee
	rlwinm r6, r31, 7, 10, 22
	cmplwi cr6, r10, 3041
	xor. r3, r4, r12
	mcrxr cr6
	rlwinm r10, r9, 9, 0, 10
	bne cr2, 6f
	addi r8, r5, -27194
	add. r30, r4, r10
6:
	cmplwi cr2, r5, 17019
	blr
k_end:
f_callee:
	blr
