	.text
	.globl k
k:
	li r3, 2
	mtctr r30
	li r9, 3
	mtctr r9
1:
	add. r6, r4, r8
	bdnz 1b
	cmpw cr2, r9, r6
	neg r12, r4
	or. r7, r8, r31
	fcmpu cr1, f4, f1
	cmplwi cr7, r7, 26597
	bl f_callee
	andi. r6, r11, 48319
	or. r7, r12, r3
	fcmpu cr0, f0, f0
	fneg. f7, f7
	cmpwi cr7, r12, 13088
	li r31, 3
	mtctr r4
	li r9, 3
	mtctr r9
2:
	stw r9, 4(r11)
	stw r31, 4(r3)
	bdnz 2b
	fcmpo cr2, f3, f7
	crxor 22, 22, 5
	mcrf cr2, cr6
	andi. r30, r30, 38619
	add r30, r10, r10
	cmplwi cr6, r11, 17678
	and r5, r8, r10
	cmplw cr1, r30, r7
	subf r31, r7, r31
	subf. r4, r11, r30
	neg. r12, r12
	blr
k_end:
f_callee:
	blr
