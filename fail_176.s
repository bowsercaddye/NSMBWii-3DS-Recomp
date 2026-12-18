	.text
	.globl k
k:
	or. r31, r10, r6
	ble cr1, 1f
	bl f_callee
	li r3, 2
	mtctr r10
	li r9, 3
	mtctr r9
2:
	lwz r4, 0(r11)
	cmpw cr0, r31, r6
	bdnz 2b
	lwz r4, 0(r11)
	cmplw cr0, r8, r3
	fcmpu cr6, f6, f3
	addi r4, r8, 14323
	srawi r10, r6, 4
	mcrxr cr0
	cmpwi cr0, r4, 1128
	li r6, 1
	mtctr r3
	li r9, 3
	mtctr r9
3:
	cmpw cr1, r7, r12
	bdnz 3b
	cmplwi cr7, r31, 8113
	lbz r12, 12(r10)
	crorc 29, 2, 29
	and r11, r31, r5
	mcrf cr7, cr7
	li r6, 1
	mtctr r8
	li r9, 3
	mtctr r9
4:
	lwz r10, 0(r9)
	stw r4, 4(r4)
	cmpw cr2, r5, r11
	bdnz 4b
	lha r8, -8(r4)
	slwi r9, r31, 23
	li r12, 3
	mtctr r3
	li r9, 3
	mtctr r9
5:
	lwz r11, 0(r31)
	add. r5, r4, r9
	cmpw cr6, r3, r11
	bdnz 5b
	extsb r30, r9
	crandc 28, 2, 18
1:
	mcrxr cr2
	mcrf cr7, cr7
	cmpw cr6, r10, r12
	mcrf cr7, cr1
	and r10, r6, r12
	subf r4, r10, r6
	crxor 27, 24, 27
	blr
k_end:
f_callee:
	blr
