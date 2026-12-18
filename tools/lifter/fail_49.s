	.text
	.globl k
k:
	fadds. f4, f2, f1
	mfcr r31
	addi r3, r10, 15698
	li r8, 3
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r30, 4(r4)
	bdnz 1b
	stw r3, 8(r5)
	srawi r3, r9, 0
	bl f_callee
	fcmpu cr6, f6, f3
	ble cr2, 2f
	li r5, 2
	mtctr r4
	li r9, 3
	mtctr r9
3:
	lwz r10, 0(r9)
	add. r6, r8, r10
	add. r10, r4, r10
	bdnz 3b
	cmplwi cr2, r5, 22704
2:
	li r7, 3
	mtctr r7
	li r9, 3
	mtctr r9
4:
	cmpw cr0, r11, r7
	stw r31, 4(r4)
	stw r5, 4(r5)
	bdnz 4b
	bne cr6, 5f
	srwi r3, r10, 31
	add r10, r8, r10
	fmr. f0, f5
	li r31, 1
	mtctr r4
	li r9, 3
	mtctr r9
6:
	cmpw cr0, r31, r7
	bdnz 6b
	mcrxr cr6
5:
	rlwinm. r31, r30, 27, 0, 15
	mcrf cr2, cr7
	bl f_callee
	mcrf cr2, cr0
	fcmpu cr6, f3, f0
	bl f_callee
	lfs f7, -4(r31)
	blr
k_end:
f_callee:
	blr
