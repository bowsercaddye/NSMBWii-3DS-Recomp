	.text
	.globl k
k:
	fcmpo cr7, f5, f4
	fcmpu cr0, f7, f5
	neg. r31, r30
	mcrxr cr2
	mcrf cr0, cr6
	stb r10, 0(r8)
	mcrxr cr7
	lfs f5, -4(r11)
	or. r4, r12, r6
	stb r30, -16(r31)
	srwi r6, r12, 9
	creqv 1, 21, 21
	crandc 25, 7, 22
	mcrxr cr0
	mcrf cr0, cr6
	bl f_callee
	xor r12, r5, r31
	rlwinm. r8, r8, 19, 10, 14
	li r8, 2
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r4, 4(r31)
	bdnz 1b
	mcrxr cr2
	cmplw cr0, r11, r10
	lha r3, 4(r3)
	slwi r30, r10, 24
	fmuls. f6, f3, f4
	xori r12, r30, 62003
	fcmpu cr2, f4, f5
	cmpw cr7, r4, r5
	addi r7, r10, 19132
	stw r9, -4(r12)
	sth r3, -16(r10)
	blr
k_end:
f_callee:
	blr
