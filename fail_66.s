	.text
	.globl k
k:
	add. r3, r11, r30
	slwi r30, r12, 29
	rlwinm r30, r5, 22, 14, 27
	cmplw cr7, r6, r5
	add r10, r3, r6
	li r8, 2
	mtctr r5
	li r9, 3
	mtctr r9
1:
	add. r3, r5, r9
	lwz r12, 0(r5)
	bdnz 1b
	crxor 10, 8, 29
	li r4, 1
	mtctr r8
	li r9, 3
	mtctr r9
2:
	lwz r11, 0(r6)
	bdnz 2b
	fcmpu cr0, f5, f3
	rlwinm r7, r7, 9, 27, 28
	addi r12, r11, 9159
	fcmpo cr6, f5, f0
	subf. r10, r7, r12
	stb r4, 16(r9)
	crorc 12, 10, 16
	mcrxr cr2
	cntlzw. r12, r6
	cmpw cr1, r12, r11
	bl f_callee
	li r7, 2
	mtctr r4
	li r9, 3
	mtctr r9
3:
	cmpw cr0, r11, r31
	lwz r8, 0(r8)
	stw r6, 4(r3)
	bdnz 3b
	cmpwi cr6, r31, 13347
	rlwinm r8, r8, 0, 1, 25
	ble cr1, 4f
4:
	cmplw cr2, r9, r11
	mcrf cr0, cr2
	mcrf cr1, cr0
	bl f_callee
	bl f_callee
	blr
k_end:
f_callee:
	blr
