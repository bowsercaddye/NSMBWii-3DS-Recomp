	.text
	.globl k
k:
	rlwinm. r31, r11, 6, 21, 30
	rlwinm. r5, r12, 17, 21, 25
	add r7, r30, r30
	mfcr r11
	addi r12, r9, 15028
	stfs f2, -4(r7)
	slwi r9, r31, 17
	fcmpo cr2, f5, f2
	lfs f3, 8(r7)
	lfs f7, -4(r10)
	stfs f0, -4(r12)
	xor. r9, r11, r11
	cmpw cr6, r6, r8
	li r4, 1
	mtctr r11
	li r9, 3
	mtctr r9
1:
	lwz r31, 0(r8)
	bdnz 1b
	andi. r10, r11, 34486
	mcrf cr6, cr1
	add r12, r30, r3
	cmplwi cr2, r9, 22924
	mcrxr cr1
	bl f_callee
	li r9, 1
	mtctr r7
	li r9, 3
	mtctr r9
2:
	lwz r3, 0(r3)
	bdnz 2b
	mcrxr cr7
	mcrxr cr7
	mcrf cr2, cr0
	andi. r11, r10, 59738
	crnand 23, 15, 30
	lbz r7, 16(r3)
	bl f_callee
	blr
k_end:
f_callee:
	blr
