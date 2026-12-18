	.text
	.globl k
k:
	bl f_callee
	lhz r8, -8(r30)
	addi r4, r8, 6298
	and r4, r3, r6
	addi r31, r10, -26385
	bl f_callee
	fsubs. f4, f4, f2
	li r11, 3
	mtctr r6
	li r9, 3
	mtctr r9
1:
	lwz r30, 0(r4)
	cmpw cr7, r4, r10
	add. r7, r9, r5
	bdnz 1b
	bne cr1, 2f
	stfs f6, -4(r30)
	addi r4, r7, -26962
2:
	stfs f2, -8(r9)
	li r9, 2
	mtctr r10
	li r9, 3
	mtctr r9
3:
	add. r5, r12, r30
	stw r5, 4(r10)
	bdnz 3b
	mfcr r3
	or. r30, r7, r8
	cmpw cr6, r6, r6
	addi r12, r8, 31343
	cmpwi cr6, r4, 5083
	crnor 4, 7, 6
	subf. r8, r8, r30
	stw r5, -8(r10)
	add. r3, r6, r3
	mcrf cr0, cr2
	lbz r4, 8(r11)
	cmpwi cr0, r10, 3010
	addi r8, r8, 23929
	lhz r9, 12(r31)
	mcrxr cr1
	subf. r5, r10, r11
	li r4, 3
	mtctr r11
	li r9, 3
	mtctr r9
4:
	stw r8, 4(r3)
	add. r4, r10, r9
	bdnz 4b
	lfs f5, 4(r3)
	li r30, 1
	mtctr r3
	li r9, 3
	mtctr r9
5:
	stw r9, 4(r31)
	bdnz 5b
	lfs f2, 8(r3)
	subf r10, r11, r5
	fcmpu cr1, f1, f0
	lfs f2, -4(r10)
	addi r8, r30, -9494
	cmpwi cr0, r9, 22523
	blr
k_end:
f_callee:
	blr
