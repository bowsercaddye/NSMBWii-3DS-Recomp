	.text
	.globl k
k:
	xor. r5, r9, r11
	mcrf cr1, cr0
	ble cr0, 1f
	crxor 19, 3, 17
	bge cr6, 2f
	bl f_callee
	ble cr7, 3f
	cmplwi cr1, r31, 7845
	mcrf cr2, cr7
	mcrxr cr0
	bl f_callee
	cmplw cr6, r8, r11
	stw r4, -12(r10)
1:
2:
	subf. r12, r30, r5
	mfcr r31
	lfs f4, -4(r5)
	lbz r31, 8(r8)
	bl f_callee
	mcrxr cr2
3:
	li r10, 3
	mtctr r5
	li r9, 3
	mtctr r9
4:
	stw r10, 4(r6)
	cmpw cr2, r4, r12
	bdnz 4b
	crxor 23, 29, 5
	stb r31, -4(r11)
	stb r12, 8(r7)
	cmplw cr6, r11, r30
	crand 15, 16, 13
	blr
k_end:
f_callee:
	blr
