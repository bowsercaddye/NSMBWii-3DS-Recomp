	.text
	.globl k
k:
	cmplwi cr6, r31, 29356
	li r7, 3
	mtctr r3
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r4, r12
	bdnz 1b
	li r10, 3
	mtctr r5
	li r9, 3
	mtctr r9
2:
	stw r31, 4(r7)
	add. r30, r3, r4
	bdnz 2b
	subf. r11, r7, r3
	lwz r30, 8(r5)
	mcrf cr6, cr2
	lwz r31, 4(r12)
	lfs f7, -4(r6)
	mcrf cr1, cr7
	rlwinm. r5, r7, 19, 8, 22
	lha r4, -12(r7)
	andi. r6, r8, 46161
	crandc 16, 31, 7
	andi. r6, r9, 43764
	stfs f7, -4(r12)
	crorc 25, 3, 2
	bl f_callee
	and. r4, r3, r7
	slwi r31, r6, 9
	srawi r10, r4, 3
	mcrxr cr7
	stfs f1, -8(r5)
	mcrxr cr7
	stw r3, 16(r10)
	mcrf cr1, cr1
	lhz r30, -4(r11)
	rlwinm. r7, r30, 19, 15, 23
	fcmpo cr1, f1, f1
	rlwinm. r12, r7, 5, 0, 3
	blr
k_end:
f_callee:
	blr
