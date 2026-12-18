	.text
	.globl k
k:
	mcrf cr2, cr7
	bne cr2, 1f
	creqv 29, 3, 29
	stb r12, 12(r7)
	li r4, 3
	mtctr r6
	li r9, 3
	mtctr r9
2:
	add. r11, r30, r12
	stw r8, 4(r8)
	cmpw cr6, r8, r11
	bdnz 2b
	crnor 8, 22, 3
	li r8, 2
	mtctr r7
	li r9, 3
	mtctr r9
3:
	lwz r31, 0(r6)
	cmpw cr6, r30, r31
	bdnz 3b
	lbz r3, -16(r4)
	stfs f4, -8(r7)
	add. r7, r12, r30
	rlwinm r6, r7, 6, 12, 18
	addi r12, r31, -18905
	fcmpo cr2, f1, f5
	fcmpo cr6, f5, f4
	mfcr r31
	stfs f0, 4(r4)
	subf. r11, r8, r8
	mfcr r31
	bl f_callee
	neg r9, r6
	sth r4, -12(r30)
	rlwinm r10, r3, 2, 5, 14
	cntlzw r4, r3
	rlwinm. r3, r30, 4, 0, 8
	fcmpu cr6, f3, f1
	rlwinm. r9, r7, 4, 1, 14
	mcrxr cr2
1:
	addi r5, r7, -12234
	rlwinm r3, r31, 1, 27, 31
	srawi r6, r30, 21
	add. r10, r3, r6
	add. r10, r30, r30
	and. r8, r30, r31
	and. r8, r4, r8
	mcrf cr2, cr7
	blr
k_end:
f_callee:
	blr
