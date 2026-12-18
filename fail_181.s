	.text
	.globl k
k:
	fcmpo cr7, f3, f4
	fcmpo cr1, f6, f3
	and. r7, r5, r9
	addi r9, r9, -19582
	lhz r7, -16(r10)
	mcrf cr6, cr7
	cmplwi cr0, r10, 19123
	xori r3, r12, 43013
	and. r8, r9, r10
	slwi r8, r8, 19
	mcrf cr1, cr7
	mcrf cr7, cr6
	cmpwi cr6, r4, 32340
	lha r7, -4(r10)
	li r5, 3
	mtctr r30
	li r9, 3
	mtctr r9
1:
	lwz r10, 0(r6)
	bdnz 1b
	mcrf cr6, cr1
	li r12, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	add. r3, r6, r11
	bdnz 2b
	lha r11, 4(r6)
	mcrf cr2, cr6
	bne cr2, 3f
3:
	xori r4, r11, 63842
	li r12, 3
	mtctr r4
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r30, r8
	bdnz 4b
	lfs f4, 4(r7)
	li r12, 3
	mtctr r30
	li r9, 3
	mtctr r9
5:
	cmpw cr0, r5, r9
	add. r9, r31, r7
	stw r11, 4(r4)
	bdnz 5b
	slwi r31, r31, 26
	xori r11, r5, 56731
	bl f_callee
	mtcrf 27, r11
	lha r8, 8(r7)
	addi r7, r11, -17738
	lfs f2, 8(r11)
	addi r12, r31, -26859
	beq cr2, 6f
	fabs. f2, f3
	lhz r7, 0(r7)
6:
	and r5, r12, r4
	blr
k_end:
f_callee:
	blr
