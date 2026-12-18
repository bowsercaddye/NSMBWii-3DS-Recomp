	.text
	.globl k
k:
	lfs f1, -4(r30)
	xor. r11, r11, r30
	cmpw cr1, r11, r11
	mtcrf 195, r8
	lfs f2, 4(r5)
	cntlzw. r30, r31
	fcmpo cr6, f1, f5
	ble cr1, 1f
	bl f_callee
	lfs f0, -4(r4)
	mcrxr cr6
	crand 0, 7, 14
	fcmpo cr0, f0, f0
	lfs f0, 4(r5)
	li r12, 1
	mtctr r4
	li r9, 3
	mtctr r9
2:
	lwz r6, 0(r11)
	cmpw cr0, r10, r9
	stw r31, 4(r9)
	bdnz 2b
	srawi r30, r12, 15
	addi r30, r3, -17998
	lhz r10, 4(r5)
	stfs f4, -4(r31)
	fcmpo cr1, f7, f0
	mcrf cr6, cr2
	xori r30, r8, 51626
	fcmpu cr6, f1, f4
1:
	subf r30, r6, r5
	cntlzw r4, r8
	addi r8, r5, 28307
	mcrf cr1, cr0
	sth r3, 4(r5)
	li r12, 1
	mtctr r31
	li r9, 3
	mtctr r9
3:
	stw r4, 4(r11)
	bdnz 3b
	addi r9, r5, -25602
	fcmpo cr2, f0, f7
	rlwinm r9, r11, 25, 13, 22
	fcmpu cr2, f4, f7
	or r11, r8, r5
	blr
k_end:
f_callee:
	blr
