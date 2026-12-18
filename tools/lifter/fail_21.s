	.text
	.globl k
k:
	bl f_callee
	li r9, 3
	mtctr r10
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r30, r11
	bdnz 1b
	slwi r9, r12, 3
	srawi r4, r11, 14
	mcrxr cr1
	li r10, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	stw r5, 4(r5)
	bdnz 2b
	mcrxr cr7
	and. r6, r10, r8
	xor. r9, r10, r11
	cmpwi cr6, r12, 9593
	fcmpo cr0, f1, f7
	subf r8, r5, r8
	fneg. f5, f4
	and. r31, r4, r11
	cmplw cr1, r7, r11
	bge cr0, 3f
	fsubs. f3, f3, f7
	li r6, 2
	mtctr r12
	li r9, 3
	mtctr r9
4:
	stw r30, 4(r31)
	bdnz 4b
	fcmpo cr6, f7, f4
	bne cr6, 5f
	neg r9, r9
	fmr. f3, f5
	li r30, 2
	mtctr r3
	li r9, 3
	mtctr r9
6:
	lwz r11, 0(r9)
	add. r12, r9, r6
	stw r30, 4(r9)
	bdnz 6b
	crand 27, 6, 29
	bl f_callee
	mcrf cr1, cr6
	cmpw cr7, r7, r11
	fcmpo cr6, f1, f7
	xori r5, r7, 36463
3:
5:
	or r7, r7, r4
	ori r31, r10, 63368
	srwi r8, r11, 26
	blr
k_end:
f_callee:
	blr
