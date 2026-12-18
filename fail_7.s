	.text
	.globl k
k:
	li r30, 1
	mtctr r8
	li r9, 3
	mtctr r9
1:
	stw r4, 4(r7)
	bdnz 1b
	fcmpu cr2, f5, f3
	rlwinm r12, r30, 23, 14, 26
	addi r6, r30, -16372
	bl f_callee
	mcrxr cr6
	mcrf cr7, cr2
	extsh. r6, r9
	xor. r31, r8, r30
	and. r30, r10, r9
	xor. r3, r30, r4
	li r7, 1
	mtctr r5
	li r9, 3
	mtctr r9
2:
	cmpw cr1, r7, r31
	lwz r5, 0(r5)
	add. r12, r11, r11
	bdnz 2b
	stw r7, 16(r3)
	xori r3, r30, 33878
	bl f_callee
	lhz r31, -4(r5)
	bge cr7, 3f
	blt cr6, 4f
4:
	and. r11, r6, r3
	stb r30, 4(r31)
	subf r11, r12, r10
	bne cr0, 5f
3:
	cmplw cr6, r10, r11
	stfs f6, -8(r31)
	andi. r12, r30, 30157
5:
	srwi r9, r31, 26
	srawi r10, r9, 9
	blr
k_end:
f_callee:
	blr
