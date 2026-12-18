	.text
	.globl k
k:
	lhz r5, 0(r12)
	and r7, r10, r11
	subf r30, r7, r5
	addi r9, r6, 11329
	lwz r10, -12(r11)
	srawi r9, r9, 4
	ori r3, r9, 62113
	stw r30, -12(r10)
	mcrf cr6, cr0
	lfs f7, 4(r31)
	add r3, r9, r7
	subf. r12, r12, r9
	bl f_callee
	cror 2, 6, 15
	cmpwi cr6, r3, 9238
	li r6, 1
	mtctr r9
	li r9, 3
	mtctr r9
1:
	add. r4, r7, r31
	bdnz 1b
	add r6, r4, r9
	rlwinm. r5, r3, 18, 18, 22
	xori r11, r4, 1163
	addi r6, r8, 16513
	srawi r12, r8, 23
	crandc 16, 23, 24
	subf r3, r11, r7
	creqv 3, 16, 23
	srawi r11, r30, 19
	cmplwi cr2, r7, 9694
	slwi r8, r7, 4
	andi. r12, r12, 53835
	add r7, r30, r11
	lfs f7, 8(r10)
	cmplwi cr2, r31, 3152
	mcrxr cr1
	slwi r7, r11, 14
	rlwinm r11, r8, 8, 13, 26
	bl f_callee
	cntlzw. r9, r31
	blr
k_end:
f_callee:
	blr
