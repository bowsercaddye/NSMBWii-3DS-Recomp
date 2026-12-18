	.text
	.globl k
k:
	crand 8, 22, 2
	stw r4, 8(r10)
	fabs. f4, f3
	bl f_callee
	lfs f4, -4(r8)
	cmpwi cr0, r7, 15043
	srawi r31, r4, 26
	li r31, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r6, r3
	add. r5, r4, r4
	cmpw cr0, r12, r6
	bdnz 1b
	cmplw cr7, r6, r30
	lha r31, 8(r30)
	fneg. f4, f6
	bgt cr6, 2f
	cmpwi cr1, r9, 18463
	rlwinm. r3, r4, 24, 22, 27
	subf. r3, r5, r30
2:
	bl f_callee
	andi. r5, r5, 4102
	fcmpu cr2, f6, f7
	rlwinm. r10, r4, 30, 0, 27
	crxor 30, 2, 2
	cror 7, 28, 4
	stfs f1, -8(r10)
	crxor 15, 21, 1
	ori r5, r11, 12780
	andi. r31, r31, 36760
	crand 23, 12, 24
	or r4, r5, r12
	fabs. f2, f2
	addi r6, r11, 7874
	lbz r30, 8(r9)
	cntlzw r7, r5
	blr
k_end:
f_callee:
	blr
