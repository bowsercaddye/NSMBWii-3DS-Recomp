	.text
	.globl k
k:
	fcmpo cr0, f6, f6
	lha r7, -12(r11)
	rlwinm r6, r6, 29, 13, 31
	mcrxr cr1
	addi r31, r31, 30848
	andi. r7, r12, 27673
	mcrf cr1, cr6
	add r10, r8, r10
	lfs f3, -4(r9)
	stfs f6, 4(r30)
	extsb r31, r3
	cmpw cr6, r11, r3
	crnand 18, 28, 3
	mcrf cr0, cr6
	lha r4, -4(r31)
	neg. r7, r31
	xor. r5, r7, r7
	cntlzw r8, r7
	fcmpu cr6, f3, f7
	cmpw cr6, r5, r3
	li r4, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	add. r6, r4, r6
	bdnz 1b
	crnor 4, 22, 8
	bl f_callee
	mcrf cr6, cr2
	neg r31, r12
	addi r11, r11, 2105
	fcmpo cr1, f3, f3
	mcrxr cr0
	sth r12, 16(r11)
	and. r12, r7, r3
	add. r11, r11, r11
	fcmpo cr7, f4, f4
	cmpwi cr6, r11, 32448
	fcmpo cr7, f4, f1
	lhz r30, -4(r7)
	mfcr r6
	blr
k_end:
f_callee:
	blr
