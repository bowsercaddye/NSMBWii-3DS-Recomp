	.text
	.globl k
k:
	or. r8, r6, r9
	fcmpo cr2, f5, f6
	li r8, 3
	mtctr r10
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r11, r3
	cmpw cr2, r12, r11
	add. r12, r30, r5
	bdnz 1b
	xor. r10, r11, r11
	mcrf cr6, cr1
	mcrxr cr2
	bl f_callee
	cmplw cr2, r12, r3
	fcmpu cr2, f2, f2
	beq cr7, 2f
	mcrf cr2, cr7
	blt cr0, 3f
	subf. r8, r3, r10
	add. r10, r31, r31
	fsubs. f7, f3, f4
	subf r10, r4, r3
	bgt cr0, 4f
	li r4, 3
	mtctr r11
	li r9, 3
	mtctr r9
5:
	stw r6, 4(r4)
	stw r3, 4(r9)
	bdnz 5b
3:
	addi r3, r6, -29721
	stfs f3, -4(r12)
2:
	slwi r7, r8, 29
	bgt cr2, 6f
	rlwinm r31, r10, 19, 4, 5
	bl f_callee
	mcrxr cr1
	addi r9, r9, -29915
	or. r9, r30, r31
	subf. r5, r7, r31
	beq cr6, 7f
4:
	xor. r6, r12, r5
6:
	rlwinm. r11, r11, 13, 11, 24
	lha r8, 12(r6)
	addi r9, r30, 913
	srwi r3, r7, 26
7:
	add. r5, r10, r3
	fabs. f5, f7
	blr
k_end:
f_callee:
	blr
