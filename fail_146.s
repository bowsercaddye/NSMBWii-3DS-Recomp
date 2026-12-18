	.text
	.globl k
k:
	mcrf cr1, cr7
	beq cr0, 1f
	fcmpo cr6, f6, f6
	xori r10, r31, 53838
	addi r7, r7, -11543
	subf r3, r9, r7
	bl f_callee
	rlwinm. r4, r8, 11, 12, 31
	subf r12, r11, r30
	bl f_callee
	and. r3, r8, r9
	cmplw cr0, r5, r11
	li r31, 3
	mtctr r10
	li r9, 3
	mtctr r9
2:
	cmpw cr2, r30, r6
	stw r4, 4(r10)
	bdnz 2b
	cmpw cr0, r5, r9
	fcmpo cr7, f0, f5
	andi. r6, r4, 24052
	fcmpo cr2, f1, f0
	rlwinm. r8, r11, 30, 1, 15
	lwz r7, 8(r6)
	lfs f3, 0(r6)
	mcrxr cr7
	bl f_callee
	subf r31, r6, r7
	srwi r7, r12, 31
	bne cr0, 3f
	bl f_callee
1:
	andi. r8, r9, 38973
	srwi r9, r11, 9
	li r11, 1
	mtctr r6
	li r9, 3
	mtctr r9
4:
	stw r12, 4(r31)
	stw r30, 4(r6)
	stw r8, 4(r11)
	bdnz 4b
	addi r12, r7, 27360
3:
	subf. r3, r6, r11
	addi r6, r31, 2747
	lfs f7, -8(r12)
	xori r31, r31, 60633
	rlwinm r4, r3, 28, 8, 13
	srwi r10, r10, 17
	blr
k_end:
f_callee:
	blr
