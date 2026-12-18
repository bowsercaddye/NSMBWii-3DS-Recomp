	.text
	.globl k
k:
	lwz r9, -16(r12)
	cmpw cr1, r5, r30
	fadds. f0, f7, f2
	fcmpo cr0, f5, f1
	mcrf cr0, cr0
	lwz r5, -8(r8)
	or. r10, r30, r8
	lbz r10, -16(r3)
	lfs f1, -4(r7)
	fcmpu cr1, f0, f3
	bl f_callee
	lfs f2, 0(r9)
	xori r4, r10, 17911
	mcrf cr1, cr6
	subf r10, r8, r3
	bgt cr2, 1f
	crorc 10, 9, 13
	lfs f4, 4(r31)
	creqv 3, 16, 16
	li r10, 2
	mtctr r7
	li r9, 3
	mtctr r9
2:
	add. r4, r31, r7
	stw r7, 4(r7)
	lwz r30, 0(r10)
	bdnz 2b
	xor. r5, r30, r31
	addi r7, r12, -30185
	li r4, 3
	mtctr r8
	li r9, 3
	mtctr r9
3:
	add. r31, r12, r5
	bdnz 3b
	fabs. f6, f6
	addi r3, r30, 31489
	mcrf cr7, cr2
	subf r10, r11, r31
	rlwinm. r5, r4, 20, 22, 22
	mcrxr cr6
	bl f_callee
	stb r10, 4(r12)
	addi r8, r30, 10696
	lfs f5, 0(r7)
1:
	stb r8, 0(r12)
	bl f_callee
	addi r10, r7, -18089
	lfs f4, 0(r30)
	blr
k_end:
f_callee:
	blr
