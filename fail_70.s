	.text
	.globl k
k:
	cror 3, 27, 6
	lfs f6, 0(r9)
	cntlzw r3, r31
	cmplw cr1, r30, r3
	mcrf cr2, cr1
	srwi r8, r10, 12
	cmplw cr1, r11, r8
	andi. r6, r3, 43722
	add. r30, r10, r10
	mcrxr cr6
	stfs f4, 8(r11)
	li r12, 1
	mtctr r3
	li r9, 3
	mtctr r9
1:
	lwz r4, 0(r5)
	bdnz 1b
	bl f_callee
	cmplwi cr1, r30, 9439
	sth r6, 4(r11)
	li r8, 2
	mtctr r11
	li r9, 3
	mtctr r9
2:
	cmpw cr1, r6, r7
	lwz r8, 0(r10)
	bdnz 2b
	sth r10, -4(r3)
	bne cr6, 3f
	ble cr1, 4f
	bl f_callee
	li r9, 2
	mtctr r11
	li r9, 3
	mtctr r9
5:
	add. r9, r10, r8
	stw r8, 4(r3)
	bdnz 5b
	cror 21, 21, 24
	lha r11, -16(r10)
	li r8, 1
	mtctr r5
	li r9, 3
	mtctr r9
6:
	cmpw cr0, r6, r30
	bdnz 6b
	slwi r3, r3, 14
	andi. r11, r5, 17983
	andi. r4, r5, 51206
3:
4:
	sth r8, 8(r31)
	blr
k_end:
f_callee:
	blr
