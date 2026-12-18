	.text
	.globl k
k:
	stw r10, -12(r6)
	addi r12, r30, 23585
	li r4, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r7, r4
	lwz r10, 0(r3)
	lwz r30, 0(r12)
	bdnz 1b
	lfs f5, 8(r30)
	bl f_callee
	cmplw cr1, r30, r7
	lfs f1, 0(r3)
	bl f_callee
	or. r3, r5, r6
	extsh. r30, r3
	mcrf cr1, cr6
	li r30, 3
	mtctr r8
	li r9, 3
	mtctr r9
2:
	stw r11, 4(r3)
	bdnz 2b
	ble cr6, 3f
	fcmpo cr2, f5, f0
	srawi r11, r4, 6
	or r10, r31, r6
	cmpw cr2, r7, r31
	mcrxr cr1
3:
	fcmpo cr0, f7, f1
	stfs f4, -4(r31)
	subf. r8, r31, r30
	li r4, 1
	mtctr r30
	li r9, 3
	mtctr r9
4:
	lwz r4, 0(r4)
	bdnz 4b
	li r8, 1
	mtctr r10
	li r9, 3
	mtctr r9
5:
	cmpw cr1, r8, r6
	lwz r5, 0(r4)
	cmpw cr7, r6, r8
	bdnz 5b
	fcmpo cr0, f1, f0
	cmplw cr2, r7, r6
	cmpw cr2, r31, r6
	rlwinm r30, r12, 18, 5, 25
	li r11, 1
	mtctr r12
	li r9, 3
	mtctr r9
6:
	stw r6, 4(r9)
	add. r4, r12, r5
	lwz r9, 0(r5)
	bdnz 6b
	mcrxr cr6
	sth r6, -12(r30)
	stw r12, 16(r30)
	addi r12, r31, -8336
	stfs f4, -4(r11)
	beq cr1, 7f
	addi r6, r5, 18661
7:
	or. r11, r6, r9
	blr
k_end:
f_callee:
	blr
