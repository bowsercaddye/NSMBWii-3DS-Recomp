	.text
	.globl k
k:
	ble cr0, 1f
	or r5, r31, r11
	cmpw cr6, r8, r3
	bl f_callee
	cmplw cr0, r11, r9
1:
	lha r10, 16(r12)
	xori r6, r5, 60421
	crnor 22, 26, 25
	li r4, 2
	mtctr r10
	li r9, 3
	mtctr r9
2:
	add. r11, r5, r4
	stw r31, 4(r30)
	bdnz 2b
	cmplwi cr2, r10, 7493
	bl f_callee
	mcrxr cr0
	lfs f5, 4(r6)
	li r5, 2
	mtctr r10
	li r9, 3
	mtctr r9
3:
	lwz r5, 0(r30)
	stw r10, 4(r10)
	bdnz 3b
	bl f_callee
	addi r4, r3, -31021
	subf. r5, r4, r12
	bl f_callee
	fcmpu cr2, f7, f2
	cmplwi cr0, r9, 20994
	stb r11, 4(r30)
	slwi r12, r3, 22
	blr
k_end:
f_callee:
	blr
