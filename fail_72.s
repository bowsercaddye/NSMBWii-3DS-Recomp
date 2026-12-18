	.text
	.globl k
k:
	cmplw cr0, r4, r9
	rlwinm r30, r12, 1, 9, 31
	fcmpo cr0, f0, f2
	stfs f0, 8(r31)
	li r6, 2
	mtctr r8
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r7, r30
	add. r31, r8, r5
	add. r12, r7, r7
	bdnz 1b
	li r31, 3
	mtctr r4
	li r9, 3
	mtctr r9
2:
	lwz r3, 0(r6)
	lwz r8, 0(r4)
	bdnz 2b
	fadds. f0, f5, f6
	bl f_callee
	mcrf cr0, cr0
	fadds. f6, f1, f5
	xor r4, r5, r9
	blr
k_end:
f_callee:
	blr
