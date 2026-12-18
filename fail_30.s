	.text
	.globl k
k:
	addi r6, r11, -32481
	or. r30, r3, r6
	li r4, 2
	mtctr r7
	li r9, 3
	mtctr r9
1:
	lwz r31, 0(r4)
	cmpw cr0, r5, r31
	bdnz 1b
	li r12, 1
	mtctr r31
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r30, r7
	add. r31, r3, r5
	bdnz 2b
	bl f_callee
	cmplwi cr7, r5, 28373
	addi r4, r9, 30713
	cmpw cr0, r4, r11
	lfs f7, 4(r11)
	li r12, 1
	mtctr r3
	li r9, 3
	mtctr r9
3:
	lwz r7, 0(r9)
	cmpw cr2, r7, r8
	bdnz 3b
	srwi r9, r10, 29
	mcrf cr2, cr1
	addi r9, r5, 16979
	sth r31, 12(r3)
	addi r12, r4, 12762
	cmplw cr6, r31, r11
	add r7, r5, r31
	stb r9, 0(r7)
	subf r7, r8, r9
	bl f_callee
	ori r30, r4, 18501
	creqv 3, 11, 16
	lbz r9, -4(r6)
	extsh r30, r4
	lfs f5, 4(r11)
	blr
k_end:
f_callee:
	blr
