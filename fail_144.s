	.text
	.globl k
k:
	mcrf cr2, cr1
	crand 20, 14, 1
	neg. r11, r4
	bge cr6, 1f
	cmplwi cr1, r4, 19977
	li r12, 1
	mtctr r12
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r3, r5
	bdnz 2b
	li r6, 3
	mtctr r30
	li r9, 3
	mtctr r9
3:
	lwz r4, 0(r6)
	bdnz 3b
	cmpw cr1, r10, r11
	cmplwi cr0, r31, 28014
1:
	fcmpo cr1, f6, f5
	and. r10, r5, r8
	blr
k_end:
f_callee:
	blr
