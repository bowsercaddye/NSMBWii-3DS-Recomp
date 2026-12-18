	.text
	.globl k
k:
	addi r10, r7, 13670
	mcrf cr7, cr1
	li r31, 1
	mtctr r8
	li r9, 3
	mtctr r9
1:
	add. r4, r6, r7
	bdnz 1b
	lbz r30, 4(r6)
	crand 27, 31, 13
	fcmpo cr6, f2, f5
	mcrxr cr0
	rlwinm r9, r30, 0, 12, 26
	li r9, 2
	mtctr r10
	li r9, 3
	mtctr r9
2:
	cmpw cr0, r3, r9
	cmpw cr7, r12, r3
	bdnz 2b
	lfs f4, 0(r6)
	srawi r6, r9, 23
	addi r3, r9, -8275
	add r11, r3, r6
	mcrxr cr7
	bl f_callee
	mcrxr cr2
	blr
k_end:
f_callee:
	blr
