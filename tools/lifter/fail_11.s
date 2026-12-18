	.text
	.globl k
k:
	addi r4, r6, 18105
	lbz r3, 4(r3)
	li r6, 3
	mtctr r9
	li r9, 3
	mtctr r9
1:
	cmpw cr1, r30, r4
	cmpw cr1, r7, r11
	lwz r9, 0(r4)
	bdnz 1b
	bl f_callee
	beq cr7, 2f
2:
	addi r9, r11, 9405
	crnor 23, 19, 28
	lbz r5, 4(r5)
	lfs f3, -4(r5)
	cmpw cr6, r6, r11
	bne cr2, 3f
	lwz r9, -12(r10)
	mcrxr cr6
	and. r12, r11, r4
	addi r11, r30, -25749
	li r7, 3
	mtctr r12
	li r9, 3
	mtctr r9
4:
	lwz r11, 0(r11)
	stw r11, 4(r11)
	bdnz 4b
	mcrxr cr1
	neg r7, r31
	srawi r5, r10, 16
	bl f_callee
	bl f_callee
	cmplw cr6, r8, r6
	subf. r31, r3, r3
3:
	crnand 9, 24, 11
	bgt cr0, 5f
	fcmpo cr0, f0, f2
5:
	lwz r5, -8(r5)
	lwz r5, -16(r11)
	add. r7, r12, r8
	ble cr2, 6f
	cmplw cr0, r7, r3
6:
	bl f_callee
	blr
k_end:
f_callee:
	blr
