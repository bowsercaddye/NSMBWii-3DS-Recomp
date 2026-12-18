	.text
	.globl k
k:
	li r30, 1
	mtctr r11
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r12, r31
	stw r8, 4(r7)
	add. r31, r8, r31
	bdnz 1b
	bge cr0, 2f
	stfs f1, -4(r11)
	bl f_callee
	bne cr6, 3f
3:
	bl f_callee
	cmplwi cr1, r3, 27496
	subf r30, r10, r30
2:
	lhz r12, 16(r11)
	blr
k_end:
f_callee:
	blr
