	.text
	.globl k
k:
	mcrxr cr6
	add r30, r12, r5
	srwi r4, r4, 30
	li r30, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	lwz r7, 0(r31)
	bdnz 1b
	bl f_callee
	addi r30, r4, -21624
	addi r7, r3, 6542
	cmpw cr1, r4, r11
	sth r11, -8(r5)
	lfs f3, 4(r5)
	srwi r7, r12, 31
	rlwinm. r31, r8, 11, 18, 20
	mcrxr cr7
	sth r3, 8(r10)
	slwi r5, r31, 0
	sth r8, -4(r10)
	ble cr6, 2f
	lbz r9, 8(r7)
	lhz r11, -4(r31)
	fcmpo cr1, f1, f6
	cmpw cr1, r30, r12
	rlwinm r30, r9, 17, 4, 30
	xor. r4, r10, r11
	cmpw cr6, r4, r5
2:
	mfcr r12
	addi r30, r10, 2799
	subf. r8, r7, r10
	mcrxr cr7
	cmplwi cr6, r7, 4812
	xori r6, r5, 30799
	subf r4, r31, r6
	mfcr r11
	fcmpu cr0, f3, f4
	mcrf cr0, cr6
	mcrf cr2, cr6
	lfs f7, 8(r5)
	blr
k_end:
f_callee:
	blr
