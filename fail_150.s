	.text
	.globl k
k:
	subf. r5, r7, r11
	andi. r3, r11, 57012
	addi r31, r6, -8927
	mcrxr cr7
	fneg. f1, f3
	subf r3, r5, r6
	crand 27, 14, 29
	subf r4, r4, r31
	mcrxr cr1
	mcrf cr7, cr1
	li r5, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	add. r8, r5, r7
	lwz r8, 0(r8)
	stw r9, 4(r4)
	bdnz 1b
	li r6, 3
	mtctr r12
	li r9, 3
	mtctr r9
2:
	stw r3, 4(r12)
	lwz r8, 0(r3)
	lwz r5, 0(r30)
	bdnz 2b
	lbz r4, 4(r12)
	cmpw cr6, r5, r10
	subf r8, r30, r4
	mcrf cr0, cr6
	andi. r12, r11, 2794
	xori r10, r5, 31638
	blr
k_end:
f_callee:
	blr
