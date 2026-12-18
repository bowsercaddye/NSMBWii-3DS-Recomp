	.text
	.globl k
k:
	xori r30, r5, 8515
	fcmpu cr6, f0, f2
	rlwinm. r5, r30, 22, 1, 29
	subf. r5, r30, r5
	fcmpo cr1, f4, f4
	mfcr r5
	addi r9, r30, -2498
	rlwinm. r5, r8, 18, 0, 24
	creqv 6, 16, 25
	rlwinm. r10, r7, 31, 1, 28
	crandc 17, 12, 20
	li r9, 2
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r6, 4(r11)
	lwz r3, 0(r30)
	bdnz 1b
	subf r30, r6, r31
	bl f_callee
	ori r3, r3, 36222
	addi r10, r8, -30184
	bl f_callee
	neg. r8, r8
	cmpw cr6, r31, r11
	fcmpo cr7, f6, f1
	stfs f5, -4(r5)
	fadds. f1, f0, f5
	srawi r7, r30, 23
	cmpwi cr2, r6, 94
	creqv 26, 19, 3
	lwz r12, 4(r8)
	bne cr7, 2f
	subf. r5, r10, r30
	lfs f6, -8(r7)
2:
	mtcrf 40, r30
	srawi r7, r12, 28
	li r3, 3
	mtctr r12
	li r9, 3
	mtctr r9
3:
	cmpw cr2, r5, r4
	stw r31, 4(r5)
	bdnz 3b
	cmpw cr7, r3, r6
	lbz r30, -8(r6)
	crand 30, 23, 23
	bl f_callee
	rlwinm. r4, r3, 31, 6, 12
	blr
k_end:
f_callee:
	blr
