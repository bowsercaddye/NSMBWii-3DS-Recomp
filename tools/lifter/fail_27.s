	.text
	.globl k
k:
	cntlzw r12, r11
	rlwinm. r6, r8, 7, 12, 13
	fcmpo cr1, f5, f0
	addi r11, r30, -26651
	mcrxr cr0
	cmplwi cr7, r12, 9419
	li r31, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r11, r12
	cmpw cr1, r12, r5
	bdnz 1b
	stb r7, -16(r10)
	mcrf cr0, cr2
	stw r9, 8(r10)
	srwi r10, r6, 3
	cmplwi cr0, r7, 16149
	stfs f3, -8(r5)
	subf r6, r7, r10
	mcrf cr7, cr0
	bl f_callee
	lfs f4, -8(r9)
	andi. r9, r6, 48617
	xori r8, r8, 19068
	li r3, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	cmpw cr0, r3, r7
	stw r10, 4(r3)
	add. r8, r7, r7
	bdnz 2b
	mcrf cr1, cr1
	srwi r3, r12, 12
	extsh. r8, r31
	crnand 16, 2, 4
	rlwinm. r6, r31, 23, 15, 26
	cmplw cr2, r5, r31
	lfs f1, -4(r30)
	subf r6, r5, r4
	rlwinm. r31, r7, 8, 12, 25
	stw r7, -12(r7)
	mcrxr cr7
	cmpw cr1, r8, r8
	extsh r5, r9
	cmplwi cr0, r30, 3626
	cmpw cr2, r7, r30
	rlwinm. r9, r3, 15, 12, 17
	blr
k_end:
f_callee:
	blr
