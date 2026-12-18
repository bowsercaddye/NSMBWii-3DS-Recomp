	.text
	.globl k
k:
	lwz r10, 4(r10)
	cmplwi cr1, r6, 2644
	srawi r11, r10, 28
	li r12, 3
	mtctr r5
	li r9, 3
	mtctr r9
1:
	stw r8, 4(r12)
	lwz r3, 0(r9)
	stw r6, 4(r6)
	bdnz 1b
	fcmpu cr6, f5, f5
	and. r11, r3, r9
	bl f_callee
	cmplw cr6, r31, r9
	lfs f0, 0(r31)
	ori r12, r8, 9031
	subf. r4, r11, r6
	and r5, r9, r5
	stfs f0, 4(r5)
	mcrf cr2, cr6
	ble cr0, 2f
	addi r31, r9, 7707
	fcmpu cr7, f5, f2
	li r31, 3
	mtctr r6
	li r9, 3
	mtctr r9
3:
	cmpw cr2, r30, r3
	cmpw cr6, r6, r31
	bdnz 3b
	li r7, 2
	mtctr r8
	li r9, 3
	mtctr r9
4:
	add. r9, r31, r10
	bdnz 4b
2:
	lfs f1, -8(r8)
	cmpwi cr2, r7, 19903
	fcmpo cr7, f0, f5
	addi r31, r12, -5643
	xor r7, r4, r7
	stfs f1, 4(r7)
	cmplwi cr0, r4, 20193
	cmplwi cr2, r8, 1601
	extsh r8, r11
	lwz r11, 0(r31)
	crorc 29, 14, 20
	sth r4, -8(r11)
	lha r31, -4(r30)
	rlwinm. r6, r11, 4, 21, 24
	blr
k_end:
f_callee:
	blr
