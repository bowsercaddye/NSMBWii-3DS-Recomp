	.text
	.globl k
k:
	mcrf cr6, cr0
	add r6, r12, r31
	andi. r4, r10, 54501
	rlwinm r4, r8, 1, 3, 16
	cmplw cr0, r10, r12
	addi r10, r10, 6685
	bl f_callee
	add r5, r7, r11
	li r31, 2
	mtctr r6
	li r9, 3
	mtctr r9
1:
	stw r11, 4(r8)
	cmpw cr6, r7, r3
	bdnz 1b
	stb r6, 16(r4)
	xor. r8, r7, r9
	mcrf cr2, cr2
	subf r7, r11, r11
	mfcr r6
	xor. r7, r7, r31
	cmplwi cr1, r8, 20864
	lwz r8, 0(r4)
	addi r9, r30, -23216
	fcmpo cr1, f0, f2
	mcrxr cr2
	lhz r8, 16(r4)
	fcmpo cr7, f1, f2
	fcmpu cr6, f4, f2
	cmpw cr1, r7, r8
	or r31, r9, r8
	bl f_callee
	cmplw cr0, r3, r10
	fcmpo cr1, f3, f3
	cror 17, 25, 21
	add r4, r11, r3
	fcmpu cr1, f7, f7
	subf r4, r6, r8
	srawi r5, r4, 26
	bl f_callee
	fcmpo cr0, f1, f1
	lbz r11, 4(r8)
	cntlzw. r9, r6
	mcrxr cr2
	bl f_callee
	blr
k_end:
f_callee:
	blr
