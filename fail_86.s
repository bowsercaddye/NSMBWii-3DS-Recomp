	.text
	.globl k
k:
	li r30, 3
	mtctr r7
	li r9, 3
	mtctr r9
1:
	add. r30, r11, r9
	add. r11, r7, r5
	bdnz 1b
	li r3, 3
	mtctr r9
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r31, r30
	stw r6, 4(r11)
	add. r8, r3, r5
	bdnz 2b
	li r11, 2
	mtctr r10
	li r9, 3
	mtctr r9
3:
	add. r6, r4, r6
	stw r11, 4(r6)
	stw r31, 4(r31)
	bdnz 3b
	stw r11, -12(r4)
	crorc 14, 17, 7
	extsb r7, r10
	cmplw cr1, r4, r31
	add. r9, r7, r7
	lfs f2, 4(r30)
	lbz r30, -12(r8)
	extsh r6, r31
	cmplwi cr7, r12, 18650
	blt cr0, 4f
	mcrxr cr7
	fcmpo cr1, f3, f6
	lfs f2, 4(r8)
	stb r3, -8(r30)
	rlwinm. r5, r4, 12, 7, 19
	mcrxr cr2
	mcrxr cr2
	slwi r8, r5, 8
	mcrxr cr7
	li r8, 3
	mtctr r9
	li r9, 3
	mtctr r9
5:
	stw r7, 4(r10)
	cmpw cr6, r10, r12
	bdnz 5b
	mcrxr cr0
	add. r11, r5, r7
	mcrf cr0, cr2
4:
	addi r8, r3, -12643
	stb r12, -16(r3)
	bl f_callee
	srwi r3, r8, 14
	blr
k_end:
f_callee:
	blr
