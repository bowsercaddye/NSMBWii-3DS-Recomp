	.text
	.globl k
k:
	slwi r11, r6, 24
	li r6, 2
	mtctr r31
	li r9, 3
	mtctr r9
1:
	add. r5, r7, r6
	bdnz 1b
	mcrf cr7, cr2
	mcrf cr6, cr6
	cmplwi cr0, r7, 26587
	crnor 17, 27, 10
	beq cr7, 2f
	lwz r31, 8(r11)
	addi r7, r8, 30506
	fcmpo cr6, f5, f2
	cmplw cr2, r10, r5
	mcrf cr7, cr0
	addi r10, r9, -19316
2:
	subf r3, r6, r11
	mcrf cr2, cr2
	crnand 20, 2, 14
	mcrf cr0, cr0
	blr
k_end:
f_callee:
	blr
