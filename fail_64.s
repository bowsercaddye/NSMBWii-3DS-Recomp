	.text
	.globl k
k:
	xor r12, r10, r7
	bne cr6, 1f
	bge cr6, 2f
	lbz r10, 16(r11)
	bl f_callee
	fcmpo cr1, f5, f6
	li r8, 2
	mtctr r7
	li r9, 3
	mtctr r9
3:
	cmpw cr1, r10, r3
	bdnz 3b
	mcrf cr6, cr7
	stfs f2, -4(r4)
	fcmpo cr1, f0, f5
	li r11, 2
	mtctr r11
	li r9, 3
	mtctr r9
4:
	lwz r12, 0(r31)
	lwz r31, 0(r10)
	bdnz 4b
	crnor 6, 11, 8
2:
	mcrxr cr6
	cmplw cr6, r8, r11
	xor. r9, r31, r6
	rlwinm r5, r10, 31, 0, 15
	li r4, 1
	mtctr r6
	li r9, 3
	mtctr r9
5:
	cmpw cr0, r10, r11
	cmpw cr1, r31, r9
	bdnz 5b
	fcmpo cr2, f0, f2
	beq cr2, 6f
	mcrxr cr2
1:
6:
	bl f_callee
	rlwinm. r11, r12, 22, 5, 20
	blr
k_end:
f_callee:
	blr
