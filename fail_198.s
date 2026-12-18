	.text
	.globl k
k:
	andi. r6, r5, 24438
	cmpw cr1, r10, r8
	xor r11, r12, r10
	sth r5, -16(r10)
	extsb r12, r5
	cmpw cr2, r6, r8
	subf r8, r7, r10
	lfs f0, 8(r3)
	li r10, 1
	mtctr r31
	li r9, 3
	mtctr r9
1:
	lwz r30, 0(r11)
	add. r8, r30, r12
	bdnz 1b
	rlwinm r4, r10, 11, 16, 31
	xor r5, r10, r6
	lfs f2, 0(r4)
	subf r31, r6, r10
	fcmpo cr6, f1, f7
	xori r3, r8, 3386
	bl f_callee
	li r10, 2
	mtctr r4
	li r9, 3
	mtctr r9
2:
	add. r12, r31, r9
	lwz r31, 0(r11)
	bdnz 2b
	andi. r12, r10, 38682
	add. r5, r5, r6
	bl f_callee
	lfs f6, -4(r30)
	li r8, 3
	mtctr r4
	li r9, 3
	mtctr r9
3:
	cmpw cr0, r31, r9
	bdnz 3b
	crxor 13, 14, 21
	fmr. f1, f1
	srawi r3, r10, 7
	slwi r5, r31, 17
	bl f_callee
	bl f_callee
	lfs f6, -4(r30)
	srawi r4, r10, 12
	blr
k_end:
f_callee:
	blr
