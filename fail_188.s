	.text
	.globl k
k:
	fcmpo cr1, f6, f7
	li r11, 3
	mtctr r31
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r6, r4
	cmpw cr0, r12, r31
	bdnz 1b
	fcmpo cr2, f6, f0
	ori r3, r6, 46534
	cmpwi cr7, r31, 26302
	srwi r10, r8, 24
	mfcr r9
	xori r31, r12, 21453
	rlwinm. r8, r7, 18, 18, 31
	subf r10, r12, r6
	ori r31, r4, 35732
	lfs f0, -8(r31)
	cmplw cr2, r31, r6
	li r3, 2
	mtctr r9
	li r9, 3
	mtctr r9
2:
	stw r11, 4(r30)
	cmpw cr1, r30, r4
	cmpw cr2, r31, r5
	bdnz 2b
	lbz r5, -8(r7)
	stb r8, -8(r30)
	andi. r3, r6, 1802
	li r11, 1
	mtctr r8
	li r9, 3
	mtctr r9
3:
	add. r30, r9, r10
	add. r8, r5, r5
	stw r9, 4(r31)
	bdnz 3b
	crxor 21, 26, 29
	lwz r8, 4(r3)
	subf. r7, r31, r12
	addi r8, r11, -18576
	mcrf cr7, cr2
	ori r11, r7, 43664
	stfs f2, -4(r9)
	blr
k_end:
f_callee:
	blr
