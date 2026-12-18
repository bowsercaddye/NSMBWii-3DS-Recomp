	.text
	.globl k
k:
	fcmpu cr1, f3, f1
	lwz r3, 0(r11)
	beq cr1, 1f
	blt cr6, 2f
	rlwinm. r5, r11, 26, 3, 17
	srwi r31, r12, 17
	stfs f7, 8(r10)
	rlwinm. r5, r30, 25, 10, 23
	rlwinm. r30, r31, 13, 5, 13
	bne cr1, 3f
	li r3, 1
	mtctr r3
	li r9, 3
	mtctr r9
4:
	cmpw cr1, r12, r9
	add. r4, r5, r5
	lwz r9, 0(r11)
	bdnz 4b
3:
	cmplw cr7, r9, r6
	creqv 12, 22, 11
	mcrxr cr6
	addi r30, r6, 364
	fcmpo cr2, f3, f3
	andi. r10, r6, 51460
	bne cr2, 5f
	cmplwi cr2, r11, 21613
	stfs f4, -8(r10)
	stfs f4, 4(r8)
1:
2:
	mcrf cr0, cr0
	subf r11, r9, r8
	lbz r11, 16(r3)
	cmplw cr0, r11, r9
	cntlzw. r8, r11
5:
	bl f_callee
	blr
k_end:
f_callee:
	blr
