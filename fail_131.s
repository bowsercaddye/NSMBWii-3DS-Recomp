	.text
	.globl k
k:
	fabs. f6, f0
	andi. r3, r30, 65103
	li r8, 3
	mtctr r9
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r30)
	lwz r30, 0(r31)
	cmpw cr6, r30, r11
	bdnz 1b
	mcrxr cr7
	and. r9, r3, r6
	stfs f5, 8(r7)
	crxor 31, 30, 0
	and. r31, r30, r4
	slwi r30, r31, 31
	addi r9, r8, -2812
	add. r12, r12, r8
	cmplwi cr7, r10, 19489
	lfs f4, -8(r5)
	lfs f2, 8(r10)
	subf. r4, r10, r4
	mcrf cr2, cr1
	fadds. f7, f5, f2
	lfs f4, -4(r10)
	add. r9, r6, r3
	mcrxr cr1
	fcmpo cr0, f6, f3
	mcrxr cr6
	stfs f4, -8(r31)
	fcmpu cr7, f4, f6
	add r9, r4, r8
	li r11, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	lwz r30, 0(r12)
	cmpw cr0, r5, r9
	bdnz 2b
	stb r6, -16(r30)
	bl f_callee
	extsh. r6, r12
	addi r7, r12, 2140
	addi r3, r6, -13206
	rlwinm r30, r8, 22, 14, 25
	blr
k_end:
f_callee:
	blr
