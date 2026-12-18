	.text
	.globl k
k:
	rlwinm. r10, r11, 1, 1, 23
	rlwinm. r7, r30, 24, 9, 17
	stfs f4, -8(r4)
	add r12, r11, r11
	mcrf cr6, cr2
	addi r12, r3, 16274
	cmplw cr6, r30, r4
	mcrf cr1, cr1
	stb r8, -8(r7)
	li r9, 2
	mtctr r8
	li r9, 3
	mtctr r9
1:
	lwz r5, 0(r31)
	bdnz 1b
	mcrf cr6, cr6
	add r7, r3, r31
	lfs f6, 0(r30)
	cmpwi cr7, r7, 24442
	bl f_callee
	lfs f5, -8(r3)
	srwi r5, r11, 18
	blr
k_end:
f_callee:
	blr
