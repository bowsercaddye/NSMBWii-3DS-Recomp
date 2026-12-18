	.text
	.globl k
k:
	or. r11, r11, r31
	lfs f4, -8(r30)
	mcrxr cr7
	lwz r10, -16(r3)
	cmpw cr2, r10, r4
	cmplw cr0, r4, r4
	bl f_callee
	cmpw cr0, r4, r6
	bl f_callee
	stb r30, 0(r30)
	or. r6, r3, r3
	sth r6, 0(r9)
	ble cr6, 1f
	mcrxr cr7
1:
	crand 9, 0, 13
	crorc 0, 19, 18
	stb r7, 4(r31)
	sth r3, 12(r8)
	and. r6, r3, r30
	andi. r6, r30, 7234
	rlwinm. r31, r5, 25, 9, 18
	rlwinm r9, r6, 20, 3, 27
	fcmpu cr2, f4, f7
	subf. r4, r6, r31
	bl f_callee
	mcrf cr0, cr1
	cmplw cr6, r30, r11
	li r11, 3
	mtctr r10
	li r9, 3
	mtctr r9
2:
	add. r10, r6, r8
	stw r31, 4(r7)
	bdnz 2b
	fabs. f6, f7
	addi r5, r9, 23631
	bl f_callee
	addi r12, r8, 20176
	lwz r5, 16(r11)
	blr
k_end:
f_callee:
	blr
