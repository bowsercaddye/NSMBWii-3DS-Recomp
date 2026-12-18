	.text
	.globl k
k:
	slwi r11, r3, 9
	fcmpo cr1, f5, f2
	bl f_callee
	stb r5, -8(r6)
	add r10, r12, r10
	lha r6, 12(r7)
	fcmpo cr2, f4, f7
	bl f_callee
	cmpwi cr2, r5, 29891
	lha r30, -4(r12)
	li r5, 3
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r6, r3, r9
	cmpw cr7, r7, r7
	bdnz 1b
	mcrf cr6, cr7
	mcrf cr7, cr7
	subf. r9, r10, r12
	cmplwi cr0, r11, 3175
	lfs f6, -4(r9)
	subf r5, r4, r5
	lwz r30, 16(r31)
	blt cr6, 2f
	rlwinm. r10, r10, 19, 16, 16
	fcmpo cr1, f3, f2
	andi. r31, r9, 17021
	crandc 6, 31, 3
	mtcrf 252, r8
	lfs f0, 4(r3)
	lha r7, -8(r3)
	srwi r5, r30, 25
2:
	li r7, 2
	mtctr r3
	li r9, 3
	mtctr r9
3:
	lwz r31, 0(r5)
	add. r7, r8, r4
	bdnz 3b
	mcrf cr0, cr7
	bne cr6, 4f
	addi r11, r31, 12246
	xori r7, r6, 21631
	bl f_callee
	cmpwi cr2, r7, 17840
	srwi r8, r10, 31
4:
	mcrf cr7, cr0
	addi r10, r4, 28037
	cntlzw. r10, r3
	blr
k_end:
f_callee:
	blr
